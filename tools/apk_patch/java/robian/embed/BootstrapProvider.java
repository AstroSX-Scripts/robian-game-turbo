package robian.embed;

import android.app.Activity;
import android.app.Application;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.hardware.display.DisplayManager;
import android.net.Uri;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;

import com.yassernull.robiangameturbo.overrides.OverrideHooks;
import com.yassernull.robiangameturbo.screen.GamePicture;
import com.yassernull.robiangameturbo.screen.ScreenHooks;

import java.io.File;

/**
 * Android creates providers before the game's own code runs, so the engine is in place before the
 * first frame. A provider belongs to one process: Processes has a subclass for each other process
 * the game has activities in.
 */
public class BootstrapProvider extends ContentProvider
        implements Application.ActivityLifecycleCallbacks {
    private MenuLink menu;

    @Override
    public boolean onCreate() {
        Context context = getContext();
        // The log once, in the main process: the others are subclasses.
        boolean logs =
                getClass() == BootstrapProvider.class && Switches.set(context, Switches.GAME_LOG);
        boolean touchesOff = Switches.set(context, Switches.TOUCHES);
        boolean engineOff = Switches.set(context, Switches.ENGINE);
        boolean loaded = false;
        if (logs || !engineOff) {
            try {
                System.loadLibrary("robian_embed");
                loaded = true;
            } catch (Throwable error) {
                Log.e(Engine.TAG, "The engine's library is not available", error);
            }
        }
        if (loaded && logs) {
            File folder = new File(new File(context.getFilesDir(), "robian"), "logs");
            Engine.startSessionLog(folder.getPath());
        }
        if (engineOff) {
            Log.w(Engine.TAG, "The engine is off in the in-game menu");
        } else if (loaded) {
            try {
                String profile = Profile.prepare(context);
                Display display =
                        ((DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE))
                                .getDisplay(Display.DEFAULT_DISPLAY);
                DisplayMetrics size = new DisplayMetrics();
                display.getRealMetrics(size);
                float fastest = display.getRefreshRate();
                for (Display.Mode mode : display.getSupportedModes())
                    fastest = Math.max(fastest, mode.getRefreshRate());
                boolean javaLayer = installJavaLayer(profile, touchesOff);
                Engine.started =
                        Engine.start(
                                profile, size.widthPixels, size.heightPixels, fastest, javaLayer);
                if (Engine.started && javaLayer) Engine.installOverrides(OverrideHooks.class);
            } catch (Throwable error) {
                Log.e(Engine.TAG, "The engine is not available; the game runs without it", error);
            }
        }
        // Some games make the provider's context the application itself, which then has none yet.
        Context application =
                context.getApplicationContext() != null ? context.getApplicationContext() : context;
        // With the engine turned off, the menu stays to turn it on again.
        if ((Engine.started || engineOff) && application instanceof Application) {
            menu = new MenuLink(application);
            File settings = new File(Profile.prepare(context));
            GamePicture.serve(settings.getParent(), settings.getName() + ".picture.0");
            ((Application) application).registerActivityLifecycleCallbacks(this);
        } else {
            Log.w(Engine.TAG, "No in-game menu: engine started=" + Engine.started);
        }
        return true;
    }

    /**
     * The screen's Java layer, shared with the Magisk module: display sizes, DPI and refresh rate
     * as the game asks Java for them, surface sizes, and Android's own drawing at the reduced size.
     */
    private static boolean installJavaLayer(String profile, boolean touchesOff) {
        try {
            if (!Engine.hookJava(ScreenHooks.class)) return false;
            ScreenHooks.setTouches(!touchesOff);
            return ScreenHooks.installFromProfile(Profile.text(profile)) > 0;
        } catch (Throwable error) {
            Log.e(Engine.TAG, "The screen's Java layer is not installed", error);
            return false;
        }
    }

    @Override
    public void onActivityStarted(Activity activity) {
        menu.started(activity);
    }

    @Override
    public void onActivityResumed(Activity activity) {
        menu.resumed(activity);
    }

    @Override
    public void onActivityStopped(Activity activity) {
        menu.stopped(activity);
    }

    @Override
    public void onActivityPaused(Activity activity) {}

    @Override
    public void onActivityCreated(Activity activity, Bundle state) {}

    @Override
    public void onActivitySaveInstanceState(Activity activity, Bundle state) {}

    @Override
    public void onActivityDestroyed(Activity activity) {}

    @Override
    public Cursor query(
            Uri uri, String[] projection, String selection, String[] arguments, String order) {
        return null;
    }

    @Override
    public String getType(Uri uri) {
        return null;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        return null;
    }

    @Override
    public int delete(Uri uri, String selection, String[] arguments) {
        return 0;
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] arguments) {
        return 0;
    }
}
