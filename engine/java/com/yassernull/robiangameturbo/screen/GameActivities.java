package com.yassernull.robiangameturbo.screen;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.widget.TextView;

import java.util.WeakHashMap;

/**
 * What kind of game an activity is, and the rules that follow from it, the same in every
 * environment: the virtual one, the patched game and the Magisk module.
 */
public final class GameActivities {
    static final String TAG = "VirtualDiag";
    public static final String JAVA = "Java Activity";

    private static String engineGame;
    private static boolean engineGameKnown;
    private static final WeakHashMap<Activity, Boolean> loggedTitles = new WeakHashMap<>();

    private GameActivities() {}

    /** The Activity kind decides how a game gets its surface and its touches. */
    public static String kind(Activity activity) {
        return kind(activity.getClass());
    }

    public static String kind(Class<?> activityClass) {
        for (Class<?> type = activityClass;
                type != null && type != Activity.class;
                type = type.getSuperclass()) {
            String name = type.getName();
            if (name.equals("android.app.NativeActivity"))
                return "NativeActivity (native window + AInputQueue)";
            if (name.equals("com.google.androidgamesdk.GameActivity"))
                return "GameActivity (SurfaceView + Java input)";
            if (name.startsWith("com.unity3d.player."))
                return "Unity (" + type.getSimpleName() + ")";
            if (name.startsWith("com.epicgames.")) return "Unreal (" + type.getSimpleName() + ")";
            if (name.startsWith("org.libsdl.app.")) return "SDL (SDLActivity)";
            if (name.startsWith("org.godotengine.")) return "Godot (" + type.getSimpleName() + ")";
            if (name.startsWith("org.cocos2dx.") || name.startsWith("com.cocos."))
                return "Cocos (" + type.getSimpleName() + ")";
            if (name.startsWith("com.badlogic.gdx."))
                return "libGDX (" + type.getSimpleName() + ")";
            if (name.startsWith("com.yoyogames."))
                return "GameMaker (" + type.getSimpleName() + ")";
            if (name.startsWith("crc64") || name.startsWith("mono."))
                return "Mono/Xamarin (" + type.getSimpleName() + ")";
        }
        return JAVA;
    }

    /**
     * Whether an activity of this kind is told the reduced display. A plain Java activity lays out
     * its own UI in the display size Android reports but gets touches in view pixels: told a
     * reduced display, every touch landed at twice its place (Exploration Lite). MonoGame keeps it
     * too: it renders at its view's size, not the display's. Their rendering is still reduced at
     * the buffer, where the viewport is mapped.
     */
    public static boolean reducesDisplay(String kind) {
        return !kind.equals(JAVA) && !kind.startsWith("Mono");
    }

    /** Whether the game draws into its activity's own window (engine::setNativeActivity). */
    public static boolean drawsIntoWindow(String kind) {
        return kind.startsWith("NativeActivity");
    }

    /** Engines that size their rendering by the surface and map touches from the view to it. */
    public static boolean followsSurfaceSize(String kind) {
        return kind.startsWith("Unity") || kind.startsWith("Unreal");
    }

    /**
     * The engine activity of a plain Java activity's app, or null. Such an activity is the game's
     * launcher (the GTA port's runs its game in a NativeActivity in another process): it offers the
     * screen's own size as the native resolution and launches the game with it, so it is told the
     * reduced display the game gets, the screen this game runs on.
     */
    public static String engineGameOf(Activity activity) {
        if (engineGameKnown) return engineGame;
        engineGameKnown = true;
        try {
            PackageInfo info =
                    activity.getPackageManager()
                            .getPackageInfo(
                                    activity.getPackageName(), PackageManager.GET_ACTIVITIES);
            if (info.activities == null) return null;
            ClassLoader loader = activity.getClassLoader();
            for (ActivityInfo declared : info.activities) {
                try {
                    String kind = kind(Class.forName(declared.name, false, loader));
                    if (reducesDisplay(kind)) {
                        engineGame = declared.name + " (" + kind + ")";
                        return engineGame;
                    }
                } catch (ClassNotFoundException | LinkageError unavailable) {
                    // Declared by a library the app leaves out.
                }
            }
        } catch (PackageManager.NameNotFoundException | RuntimeException error) {
            Log.w(TAG, "Cannot list the activities of " + activity.getPackageName(), error);
        }
        return null;
    }

    /**
     * A game window draws its own screen: an action bar or title bar left by the theme (Minecraft
     * showed its name across the top) is hidden.
     */
    public static void hideTitle(Activity activity, View decor) {
        if (kind(activity).equals(JAVA)) return;
        try {
            android.app.ActionBar bar = activity.getActionBar();
            if (bar != null && bar.isShowing()) {
                bar.hide();
                Log.i(TAG, "Hid the action bar of game window " + activity.getClass().getName());
            }
        } catch (RuntimeException ignored) {
            // AppCompat windows have no framework action bar.
        }
        try {
            Object bar = activity.getClass().getMethod("getSupportActionBar").invoke(activity);
            if (bar != null && (Boolean) bar.getClass().getMethod("isShowing").invoke(bar)) {
                bar.getClass().getMethod("hide").invoke(bar);
                Log.i(
                        TAG,
                        "Hid the AppCompat action bar of game window "
                                + activity.getClass().getName());
            }
        } catch (ReflectiveOperationException | RuntimeException ignored) {
            // Not an AppCompat activity.
        }
        CharSequence title = activity.getTitle();
        if (decor != null && title != null && title.length() > 0)
            hideTitleViews(decor, title.toString(), activity);
    }

    /**
     * A visible title text inside a bar (action bar, toolbar or title container) is hidden with its
     * bar.
     */
    private static void hideTitleViews(View view, String title, Activity activity) {
        if (view.getVisibility() != View.VISIBLE) return;
        if (view instanceof TextView && title.contentEquals(((TextView) view).getText())) {
            StringBuilder chain = new StringBuilder(view.getClass().getSimpleName());
            for (ViewParent parent = view.getParent();
                    parent instanceof View;
                    parent = parent.getParent()) {
                View bar = (View) parent;
                String name = bar.getClass().getName();
                chain.append(" < ").append(bar.getClass().getSimpleName());
                boolean titleBar =
                        name.contains("ActionBar")
                                || name.contains("Toolbar")
                                || bar.getId() == android.R.id.title
                                || (bar.getId() != View.NO_ID
                                        && "title_container".equals(resourceName(bar)));
                if (titleBar) {
                    bar.setVisibility(View.GONE);
                    Log.i(
                            TAG,
                            "Hid title bar \""
                                    + title
                                    + "\" of game window "
                                    + activity.getClass().getName()
                                    + ": "
                                    + chain);
                    return;
                }
            }
            synchronized (loggedTitles) {
                if (loggedTitles.put(activity, true) == null)
                    Log.i(
                            TAG,
                            "Title text \""
                                    + title
                                    + "\" shown outside a bar, left as is: "
                                    + chain);
            }
            return;
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i)
                hideTitleViews(group.getChildAt(i), title, activity);
        }
    }

    private static String resourceName(View view) {
        try {
            return view.getResources().getResourceEntryName(view.getId());
        } catch (RuntimeException unnamed) {
            return "";
        }
    }
}
