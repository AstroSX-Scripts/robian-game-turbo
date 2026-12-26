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
import com.yassernull.robiangameturbo.screen.GameActivities;
import com.yassernull.robiangameturbo.screen.TouchSpace;
import com.yassernull.robiangameturbo.screen.WindowRaster;
import java.lang.reflect.Array;
import java.lang.reflect.Constructor;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Display information and resource overrides scoped to one guest process. */
public final class VirtualScreen {
    private static final Pattern RESOLUTION = Pattern.compile("(\\d+)\\s*[xX]\\s*(\\d+)");
    private static int width, height, density;
    // The real display, from the first DisplayInfo seen, before any override.
    private static int realWidth, realHeight, realDensity;
    private static float refreshRate;
    private static int frameGenMultiplier = 1;
    private static boolean loggedDisplay;
    private static boolean loggedQueries;
    private static final WeakHashMap<View, Boolean> rasterViews = new WeakHashMap<>();
    private static boolean loggedRaster, warnedRaster;
    private static final WeakHashMap<View, String> fixedSurfaces = new WeakHashMap<>();
    private static final WeakHashMap<Activity, String> diagnosedViews = new WeakHashMap<>();
    private static final String DIAG = "VirtualDiag";

    public static boolean isEnabled() {
        return width > 0 || density > 0 || refreshRate > 0;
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

    public static void configure(String resolution, String fps, String dpi,
                                 boolean frameGenEnabled, int frameGenLevel) {
        width = height = density = 0;
        refreshRate = rate(fps);
        frameGenMultiplier = frameGenEnabled && frameGenLevel >= 1 ? Math.min(frameGenLevel, 16) : 1;
        Matcher size = RESOLUTION.matcher(resolution.trim());
        if (size.matches()) {
            int w = dimension(size.group(1)), h = dimension(size.group(2));
            if (w > 0 && h > 0) { width = w; height = h; }
        }
        int requestedDensity = dimension(dpi);
        if (requestedDensity >= 32 && requestedDensity <= 2000) density = requestedDensity;
        if (isEnabled()) {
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
    /**
     * False while the game's current activity is a plain Java activity (no known engine).
     * Such games lay out their own UI in the display size Android reports, but get
     * touches in view pixels: told a reduced display, every touch landed at twice its
     * place (Exploration Lite). They keep the real display; their rendering is still
     * reduced at the buffer, where the viewport is mapped. MonoGame (Mono/Xamarin)
     * keeps it too: it renders at its view's size, not the display's, and Stardew
     * Valley laid out its screen for a reduced display taken while the activity
     * was still portrait (360x792 in a 2376x1080 view). Engines that size their
     * rendering from the display (Unity, Unreal, ...) are given the reduced one,
     * and so is a Java launcher of such a game (see engineGameOf).
     */
    private static volatile boolean reducesDisplay = true;

    /**
     * Set while the current activity is a Java launcher of an engine game: its
     * interface is laid out for the real screen (Configuration's dp sizes), as
     * it is drawn and touched in window pixels; only pixel sizes are reduced.
     */
    private static volatile boolean launcherDisplay;

    private static boolean reducesDisplay() {
        return width > 0 && reducesDisplay;
    }

    private static void chooseDisplayFor(Activity activity) {
        String kind = GameActivities.kind(activity);
        boolean reduce = GameActivities.reducesDisplay(kind);
        String game = reduce || width == 0 || !kind.equals(GameActivities.JAVA) ? null : GameActivities.engineGameOf(activity);
        boolean launcher = game != null;
        if (launcher) reduce = true;
        if (reduce != reducesDisplay || launcher != launcherDisplay || !loggedDisplayChoice) {
            loggedDisplayChoice = true;
            if (width > 0) Log.i(DIAG, "Display " + (reduce ? "reduced to " + width + "x" + height : "kept at the real size")
                    + " for " + activity.getClass().getName() + " kind=" + kind
                    + (launcher ? ": the launcher of " + game + ", offered the display its game gets; layout keeps the window's size"
                    : reduce ? "" : ": its engine sizes its rendering by the view, which is reduced at the buffer"));
        }
        launcherDisplay = launcher;
        reducesDisplay = reduce;
        try {
            NativeCore.setVirtualNativeActivity(GameActivities.drawsIntoWindow(kind));
            ensureRealDisplay(activity);
            NativeCore.setVirtualDisplayDensity(toldDensity(), density <= 0);
        } catch (UnsatisfiedLinkError notLoaded) {
            Log.w(DIAG, "The engine is not loaded; the window keeps its own size", notLoaded);
        }
    }

    private static boolean loggedDisplayChoice;

    /** The display's physical pixels per inch, as the system reports them. */
    private static volatile float realXDpi, realYDpi;

    /**
     * Factor for the physical DPI of a reduced display, so that its size in
     * inches stays the screen's: a game that sizes its interface by the
     * physical screen (the GTA port's settings, given 792 pixels at 512 DPI,
     * a 1.5 inch screen) drew it zoomed in. 0 when the display is not reduced.
     */
    private static float reducedDpiScale(int[] size) {
        if (!reducesDisplay() || realXDpi <= 0 || realYDpi <= 0 || realWidth <= 0 || realHeight <= 0) return 0;
        float scale = (float) Math.max(size[0], size[1]) / Math.max(realWidth, realHeight);
        return scale > 0 && scale < 1 ? scale : 0;
    }

    /** The real density reduced as the resolution is, so that an interface keeps its size on the screen. */
    private static int followedDensity() {
        int longer = Math.max(realWidth, realHeight), reduced = Math.max(width, height);
        if (density > 0 || realDensity <= 0 || reduced <= 0 || reduced >= longer) return 0;
        return Math.max(1, Math.round((float) realDensity * reduced / longer));
    }

    /**
     * The density the current activity is told, or 0 for the display's own: the chosen DPI, or
     * without one {@link #followedDensity}. A launcher's interface is drawn in window pixels,
     * and so are the controls of a game that maps its own touches.
     */
    private static int toldDensity() {
        if (density > 0) return density;
        if (!loggedDisplayChoice || !reducesDisplay() || launcherDisplay) return 0;
        try {
            if (NativeCore.mapsVirtualWindowTouches()) return 0;
        } catch (UnsatisfiedLinkError notLoaded) {
            return 0;
        }
        return followedDensity();
    }

    /** The real display in the orientation of |like|. */
    private static int[] realSize(int[] like) {
        if (realWidth <= 0 || realHeight <= 0) return like;
        int longer = Math.max(realWidth, realHeight), shorter = Math.min(realWidth, realHeight);
        return like[0] > like[1] ? new int[]{longer, shorter} : new int[]{shorter, longer};
    }

    private static int[] logicalSize(int currentWidth, int currentHeight) {
        if (!reducesDisplay()) return new int[]{currentWidth, currentHeight};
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

    /** Learns the real display size, through the DisplayInfo hook, if not yet known. */
    private static void ensureRealDisplay(Context context) {
        if (realWidth != 0 || width == 0) return;
        try {
            WindowManager manager = (WindowManager) context.getSystemService(Context.WINDOW_SERVICE);
            if (manager != null) manager.getDefaultDisplay().getRealSize(new Point());
        } catch (RuntimeException ignored) {
            // Native code then treats reduced-size surfaces as shown at that size.
        }
    }

    public static Object displayInfo(Object original) {
        if (original == null || !isEnabled()) return original;
        try {
            Class<?> type = original.getClass();
            Object info = type.getDeclaredConstructor().newInstance();
            type.getMethod("copyFrom", type).invoke(info, original);
            int oldWidth = (int) get(info, "logicalWidth"), oldHeight = (int) get(info, "logicalHeight");
            if (realWidth == 0 && oldWidth > 0 && oldHeight > 0) {
                realWidth = oldWidth; realHeight = oldHeight;
                realDensity = (int) get(info, "logicalDensityDpi");
                try {
                    NativeCore.setVirtualWindowSize(realWidth, realHeight);
                } catch (Throwable notLoaded) {
                    // configureRenderer() passes it on once the library is loaded.
                }
            }
            if (realXDpi == 0) {
                Object x = get(info, "physicalXDpi"), y = get(info, "physicalYDpi");
                if (x instanceof Float && y instanceof Float) { realXDpi = (Float) x; realYDpi = (Float) y; }
            }
            int[] size = logicalSize(oldWidth, oldHeight);
            set(info, "logicalWidth", size[0]); set(info, "logicalHeight", size[1]);
            float dpiScale = reducedDpiScale(size);
            if (dpiScale > 0) {
                set(info, "physicalXDpi", realXDpi * dpiScale);
                set(info, "physicalYDpi", realYDpi * dpiScale);
            }
            if (width > 0) {
                set(info, "appWidth", size[0]); set(info, "appHeight", size[1]);
                set(info, "smallestNominalAppWidth", Math.min(size[0], size[1]));
                set(info, "smallestNominalAppHeight", Math.min(size[0], size[1]));
                set(info, "largestNominalAppWidth", Math.max(size[0], size[1]));
                set(info, "largestNominalAppHeight", Math.max(size[0], size[1]));
            }
            int told = toldDensity();
            if (told > 0) set(info, "logicalDensityDpi", told);
            if (width > 0 || refreshRate > 0) {
                int currentId = (int) get(info, "modeId");
                Display.Mode[] realModes = (Display.Mode[]) get(info, "supportedModes");
                if (realModes == null || realModes.length == 0) return info;
                Display.Mode activeMode = realModes[0];
                for (Display.Mode mode : realModes) if (mode.getModeId() == currentId) activeMode = mode;
                // The chosen resolution and refresh rate are the only mode the game sees.
                Display.Mode chosen = (Display.Mode) createMode(currentId, reducesDisplay() ? width : activeMode.getPhysicalWidth(),
                        reducesDisplay() ? height : activeMode.getPhysicalHeight(), refreshRate > 0 ? refreshRate : activeMode.getRefreshRate());
                Object modes = Array.newInstance(Display.Mode.class, 1);
                Array.set(modes, 0, chosen);
                set(info, "supportedModes", modes);
                set(info, "appsSupportedModes", modes);
                set(info, "supportedRefreshRates", new float[]{chosen.getRefreshRate()});
                set(info, "defaultModeId", currentId);
                if (refreshRate > 0) {
                    set(info, "renderFrameRate", refreshRate);
                    set(info, "refreshRateOverride", refreshRate);
                }
            }
            if (!loggedDisplay) { Log.i("VirtualScreen", "Guest display active=" + size[0] + "x" + size[1] + " physical=" + oldWidth + "x" + oldHeight); loggedDisplay = true; }
            return info;
        } catch (Exception e) {
            if (!loggedDisplay) { Log.w("VirtualScreen", "Cannot override display information", e); loggedDisplay = true; }
            return original;
        }
    }

    @SuppressWarnings("deprecation")
    public static void applyResources(Context context) {
        if (width == 0 && density == 0) return;
        if (context instanceof Activity) {
            chooseDisplayFor((Activity) context);
            Context application = context.getApplicationContext();
            if (application != null && toldDensity() > 0) applyResources(application);
        }
        Resources resources = context.getResources();
        DisplayMetrics metrics = new DisplayMetrics();
        metrics.setTo(resources.getDisplayMetrics());
        int[] size = logicalSize(metrics.widthPixels, metrics.heightPixels);
        metrics.widthPixels = size[0]; metrics.heightPixels = size[1];
        float dpiScale = reducedDpiScale(size);
        if (dpiScale > 0) { metrics.xdpi = realXDpi * dpiScale; metrics.ydpi = realYDpi * dpiScale; }
        int told = toldDensity();
        // Resources shared with an activity that was told a followed density get their own back.
        if (told == 0 && realDensity > 0 && metrics.densityDpi == followedDensity()) told = realDensity;
        if (told > 0) {
            float fontScale = metrics.density > 0 ? metrics.scaledDensity / metrics.density : 1;
            metrics.densityDpi = told;
            metrics.density = told / 160f;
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
        if (told > 0) {
            set(metrics, "noncompatDensityDpi", told);
            set(metrics, "noncompatDensity", metrics.density);
            set(metrics, "noncompatScaledDensity", metrics.scaledDensity);
        }
        config.densityDpi = metrics.densityDpi;
        int[] layout = launcherDisplay ? realSize(size) : size;
        config.screenWidthDp = Math.max(1, Math.round(layout[0] / metrics.density));
        config.screenHeightDp = Math.max(1, Math.round(layout[1] / metrics.density));
        config.smallestScreenWidthDp = Math.min(config.screenWidthDp, config.screenHeightDp);
        resources.updateConfiguration(config, metrics);
    }

    /** How a touch in window pixels maps into a Java-surface game's screen (TouchSpace), or null. */
    public static float[] javaTouchSpace(View decor) {
        try {
            return TouchSpace.of(decor, NativeCore.getVirtualTouchScale());
        } catch (Throwable unavailable) {
            return null;
        }
    }

    /** The game's SurfaceViews and TextureViews with their view and surface sizes, for diagnostics. */
    public static String surfacesOf(View root) {
        if (root == null) return "";
        String found = describeSurfaces(root, new StringBuilder(), 0);
        return found.isEmpty() ? " none (draws to the window itself)" : found;
    }

    /** Surface-backed views and their sizes against the window and the reported display. */
    private static String describeSurfaces(View view, StringBuilder out, int depth) {
        if (view instanceof android.view.SurfaceView) {
            android.view.SurfaceView surface = (android.view.SurfaceView) view;
            Rect frame = surface.getHolder().getSurfaceFrame();
            out.append(" [").append(view.getClass().getName()).append(view instanceof android.opengl.GLSurfaceView ? " (GLSurfaceView)" : "")
                    .append(" view=").append(view.getWidth()).append('x').append(view.getHeight())
                    .append(" surface=").append(frame.width()).append('x').append(frame.height()).append(']');
        } else if (view instanceof android.view.TextureView) {
            out.append(" [").append(view.getClass().getName()).append(" (TextureView) view=")
                    .append(view.getWidth()).append('x').append(view.getHeight()).append(']');
        }
        if (view instanceof android.view.ViewGroup && depth < 12) {
            android.view.ViewGroup group = (android.view.ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) describeSurfaces(group.getChildAt(i), out, depth + 1);
        }
        return out.toString();
    }

    /**
     * A configuration change the activity handles itself (a rotation in a
     * NativeActivity) gives its resources the real display again: put the
     * reduced one back, or the game sizes part of its rendering by each.
     */
    private static void keepReducedDisplay(Activity activity) {
        if (!reducesDisplay()) return;
        DisplayMetrics metrics = activity.getResources().getDisplayMetrics();
        int[] size = logicalSize(metrics.widthPixels, metrics.heightPixels);
        if (size[0] == metrics.widthPixels && size[1] == metrics.heightPixels) return;
        Log.i(DIAG, "Display " + metrics.widthPixels + "x" + metrics.heightPixels + " after a configuration change; reduced to "
                + size[0] + "x" + size[1] + " again for " + activity.getClass().getName());
        applyResources(activity);
    }

    private static void diagnoseWindow(Activity activity, View decor) {
        if (decor.getWidth() <= 0) return;
        StringBuilder surfaces = new StringBuilder();
        describeSurfaces(decor, surfaces, 0);
        DisplayMetrics metrics = activity.getResources().getDisplayMetrics();
        String line = "Window " + activity.getClass().getName() + " kind=" + GameActivities.kind(activity)
                + " window=" + decor.getWidth() + "x" + decor.getHeight()
                + " display=" + metrics.widthPixels + "x" + metrics.heightPixels + "@" + metrics.densityDpi + "dpi"
                + " surfaces:" + (surfaces.length() == 0 ? " none (draws to the window itself)" : surfaces.toString());
        if (line.equals(diagnosedViews.get(activity))) return;
        diagnosedViews.put(activity, line);
        Log.i(DIAG, line);
    }

    /**
     * One size for the game's surface on every path. The native window and the
     * EGL/Vulkan buffers already have the reduced size; a SurfaceView left at
     * its view size tells Java (surfaceChanged, and engines that read it, as
     * Unity's Screen size does) the screen size instead, and a game that sizes
     * some targets from each side fails (Hollow Knight: color 2376x1080 against
     * depth 1267x576). SurfaceHolder.setFixedSize gives Java the same reduced
     * size; the compositor stretches it over the view, as for the engines' own
     * resolution scaling, which also scales their touch input. Only for engines
     * known to do that: others take touches in view pixels as their surface
     * size, and keep the screen-sized SurfaceView.
     */
    private static void fixSurfaceSizes(Activity activity, View decor) {
        if (width == 0 || decor.getWidth() <= 0 || decor.getHeight() <= 0) return;
        String kind = GameActivities.kind(activity);
        if (!GameActivities.followsSurfaceSize(kind)) return;
        fixSurfaces(decor, decor, kind);
    }

    private static void fixSurfaces(View view, View decor, String kind) {
        if (view instanceof android.view.SurfaceView && view.getWidth() * 20 >= decor.getWidth() * 17
                && view.getHeight() * 20 >= decor.getHeight() * 17) {
            int[] reduced = logicalSize(decor.getWidth(), decor.getHeight());
            int fixedWidth = Math.max(1, Math.round((float) view.getWidth() * reduced[0] / decor.getWidth()));
            int fixedHeight = Math.max(1, Math.round((float) view.getHeight() * reduced[1] / decor.getHeight()));
            String size = fixedWidth + "x" + fixedHeight;
            if (!size.equals(fixedSurfaces.get(view))) {
                fixedSurfaces.put(view, size);
                ((android.view.SurfaceView) view).getHolder().setFixedSize(fixedWidth, fixedHeight);
                Log.i(DIAG, "Surface size fixed to " + size + " for " + kind + " (view "
                        + view.getWidth() + "x" + view.getHeight() + "): Java and native report one size");
            }
        }
        if (view instanceof android.view.ViewGroup) {
            android.view.ViewGroup group = (android.view.ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) fixSurfaces(group.getChildAt(i), decor, kind);
        }
    }

    // Mirrors coversScreen in engine/screen/size.cpp.
    private static boolean coversScreen(int viewWidth, int viewHeight) {
        if (realWidth <= 0 || realHeight <= 0 || viewWidth <= 0 || viewHeight <= 0) return true;
        int screenWidth = realWidth, screenHeight = realHeight;
        if ((screenWidth > screenHeight) != (viewWidth > viewHeight)) {
            screenWidth = realHeight;
            screenHeight = realWidth;
        }
        return viewWidth * 100 >= screenWidth * 85 && viewHeight * 100 >= screenHeight * 85;
    }

    /**
     * Native code reduces the buffer of every window that covers the screen,
     * so each one's HWUI drawing is scaled to it; layout and input keep the
     * window's size. Any other window keeps its buffer, and its drawing scale 1:
     * a dialog's surface also holds its shadow, so its view and surface sizes differ.
     */
    private static void rasterize(View root) {
        synchronized (rasterViews) {
            if (rasterViews.containsKey(root)) return;
            rasterViews.put(root, true);
        }
        WeakReference<View> weak = new WeakReference<>(root);
        root.getViewTreeObserver().addOnPreDrawListener(() -> {
            View view = weak.get();
            if (view == null || width == 0) return true;
            try {
                if (!coversScreen(view.getWidth(), view.getHeight())) WindowRaster.clearView(view);
                else if (WindowRaster.applyView(view, width, height) && !loggedRaster) {
                    loggedRaster = true;
                    Log.i("VirtualScreen", "HWUI root drawing scaled to render buffer");
                }
            } catch (ReflectiveOperationException | RuntimeException error) {
                if (!warnedRaster) { warnedRaster = true; Log.w("VirtualScreen", "Cannot scale HWUI root", error); }
            }
            return true;
        });
    }

    /** WindowManagerGlobal's list of window roots, scaling each root it is given. */
    private static final class WindowRoots extends ArrayList<View> {
        WindowRoots(java.util.Collection<View> roots) { super(roots); }

        @Override
        public boolean add(View root) {
            if (root != null) {
                if (windowLogBudget > 0) {
                    --windowLogBudget;
                    Object params = root.getLayoutParams();
                    Log.i(DIAG, "Window added: " + root.getClass().getSimpleName()
                            + (params instanceof WindowManager.LayoutParams ? " \"" + ((WindowManager.LayoutParams) params).getTitle()
                            + "\" type=" + ((WindowManager.LayoutParams) params).type : "")
                            + "; drawing scaled to its buffer when it covers the screen");
                }
                rasterize(root);
            }
            return super.add(root);
        }
    }

    private static boolean watchingRoots;
    private static int windowLogBudget = 8;

    /**
     * Every window of the process is a root WindowManagerGlobal adds: an
     * activity's, and a dialog's over it, which the GTA port's launcher shows
     * its settings in. Unscaled, a dialog covering the screen drew at screen
     * size into the reduced buffer, and the compositor showed one corner of it
     * stretched over the screen.
     */
    @SuppressWarnings("unchecked")
    private static void watchWindowRoots() {
        if (watchingRoots) return;
        watchingRoots = true;
        try {
            Class<?> type = Class.forName("android.view.WindowManagerGlobal");
            Object global = type.getMethod("getInstance").invoke(null);
            java.lang.reflect.Field lock = type.getDeclaredField("mLock");
            java.lang.reflect.Field views = type.getDeclaredField("mViews");
            lock.setAccessible(true);
            views.setAccessible(true);
            synchronized (lock.get(global)) {
                Object current = views.get(global);
                if (current instanceof WindowRoots) return;
                WindowRoots roots = new WindowRoots((List<View>) current);
                views.set(global, roots);
                for (View root : roots) rasterize(root);
            }
            Log.i(DIAG, "Every window of the process now draws to its render buffer, dialogs included");
        } catch (ReflectiveOperationException | RuntimeException error) {
            Log.w(DIAG, "Cannot watch the process windows; only activity windows are scaled", error);
        }
    }

    public static void applyWindow(Activity activity) {
        ensureRealDisplay(activity);
        if (!diagnosedViews.containsKey(activity)) {
            diagnosedViews.put(activity, "");
            Log.i(DIAG, "Activity " + activity.getClass().getName() + " kind=" + GameActivities.kind(activity)
                    + " resolution=" + (width > 0 ? width + "x" + height : "native"));
            View decor = activity.getWindow().getDecorView();
            WeakReference<Activity> weakActivity = new WeakReference<>(activity);
            WeakReference<View> weakDecor = new WeakReference<>(decor);
            // Runs at each layout; logs again only when the window or its surfaces change size.
            decor.getViewTreeObserver().addOnGlobalLayoutListener(() -> {
                Activity owner = weakActivity.get();
                View root = weakDecor.get();
                if (owner == null || root == null) return;
                GameActivities.hideTitle(owner, root);
                keepReducedDisplay(owner);
                fixSurfaceSizes(owner, root);
                diagnoseWindow(owner, root);
            });
        }
        if (width > 0) {
            watchWindowRoots();
            rasterize(activity.getWindow().getDecorView());
        }
        // Some OEM refresh-rate policies cap NativeActivity at 60 Hz unless the
        // Activity window also requests the output rate. Keep the native surface
        // hint for live updates, and establish headroom here at launch.
        float displayMax = 0f;
        Display display = activity.getWindowManager().getDefaultDisplay();
        for (Display.Mode mode : display.getSupportedModes()) {
            displayMax = Math.max(displayMax, mode.getRefreshRate());
        }
        float targetRefreshRate = refreshRate > 0 ? refreshRate
                : frameGenMultiplier > 1 ? displayMax : 0f;
        if (displayMax > 0) targetRefreshRate = Math.min(targetRefreshRate, displayMax);
        if (targetRefreshRate > 0) {
            WindowManager.LayoutParams attributes = activity.getWindow().getAttributes();
            attributes.preferredDisplayModeId = 0;
            attributes.preferredRefreshRate = targetRefreshRate;
            activity.getWindow().setAttributes(attributes);
        }
        if (!loggedQueries && (width > 0 || refreshRate > 0 || density > 0)) {
            Point size = new Point();
            display.getRealSize(size);
            Log.i("VirtualScreen", "Guest Display queries: " + size.x + "x" + size.y + " @ " + display.getRefreshRate() + " Hz");
            loggedQueries = true;
        }
    }
}
