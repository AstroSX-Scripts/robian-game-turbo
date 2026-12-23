package rgt.embed;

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

/**
 * Android creates providers before the game's own code runs, so the engine is in place before the
 * first frame. A provider belongs to one process: patch_apk.py adds a subclass for each other
 * process the game has activities in.
 */
public class BootstrapProvider extends ContentProvider implements Application.ActivityLifecycleCallbacks {
    private Menu menu;

    @Override
    public boolean onCreate() {
        Context context = getContext();
        try {
            Profile.open(context);
            Display display = ((DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE)).getDisplay(Display.DEFAULT_DISPLAY);
            DisplayMetrics size = new DisplayMetrics();
            display.getRealMetrics(size);
            float fastest = display.getRefreshRate();
            for (Display.Mode mode : display.getSupportedModes()) fastest = Math.max(fastest, mode.getRefreshRate());
            System.loadLibrary("rgt_embed");
            Engine.started = Engine.start(Profile.path(), size.widthPixels, size.heightPixels, fastest);
        } catch (Throwable error) {
            Log.e(Engine.TAG, "The engine is not available; the game runs without it", error);
        }
        if (Engine.started && context.getApplicationContext() instanceof Application) {
            ((Application) context.getApplicationContext()).registerActivityLifecycleCallbacks(this);
        } else if (Engine.started && context instanceof Application) {
            ((Application) context).registerActivityLifecycleCallbacks(this);
        } else {
            Log.w(Engine.TAG, "No in-game menu: engine started=" + Engine.started);
        }
        return true;
    }

    @Override
    public void onActivityResumed(Activity activity) {
        try {
            Touches.install(activity);
            if (menu != null) menu.detach();
            menu = new Menu(activity);
            menu.attach();
        } catch (Throwable error) {
            Log.e(Engine.TAG, "Could not show the in-game menu", error);
        }
    }

    @Override
    public void onActivityPaused(Activity activity) {
        if (menu == null || menu.activity != activity) return;
        menu.detach();
        menu = null;
    }

    @Override public void onActivityCreated(Activity activity, Bundle state) {}
    @Override public void onActivityStarted(Activity activity) {}
    @Override public void onActivityStopped(Activity activity) {}
    @Override public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
    @Override public void onActivityDestroyed(Activity activity) {}

    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] arguments, String order) { return null; }
    @Override public String getType(Uri uri) { return null; }
    @Override public Uri insert(Uri uri, ContentValues values) { return null; }
    @Override public int delete(Uri uri, String selection, String[] arguments) { return 0; }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] arguments) { return 0; }
}
