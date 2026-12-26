package robian.embed;

import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Binder;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Parcel;
import android.util.Log;

import dalvik.system.DexClassLoader;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.util.zip.GZIPInputStream;

/**
 * Shows the app's own in-game menu, from the app's classes and resources packed into this game. Its
 * process holds nothing of the game, so neither can slow down or break the other. It lives as long
 * as an activity of the game is on screen and bound to it (see MenuLink).
 */
public final class MenuService extends Service {
    static final String PROCESS = ":robian_menu";
    static final int SHOW = IBinder.FIRST_CALL_TRANSACTION;
    private static final String ENTRY = "com.yassernull.robiangameturbo.core.embed.EmbeddedMenu";

    private final Handler main = new Handler(Looper.getMainLooper());
    // Kept while Android keeps the process: coming back to the game shows the menu at once.
    private static Object menu;
    private static Method show, hide, screenTurned;

    private IBinder activity;
    private boolean ended;

    private final Binder link =
            new Binder() {
                @Override
                protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
                    if (code != SHOW) return false;
                    IBinder window = data.readStrongBinder();
                    main.post(
                            () -> {
                                if (ended) return;
                                activity = window;
                                call(show, activity);
                            });
                    return true;
                }
            };

    @Override
    public void onCreate() {
        super.onCreate();
        if (Build.VERSION.SDK_INT < 24) return; // as the engine
        if (menu != null) {
            call(show, activity);
            return;
        }
        new Thread(
                        () -> {
                            try {
                                File archive = unpack(this);
                                main.post(() -> open(archive));
                            } catch (IOException | RuntimeException error) {
                                Log.e(Engine.TAG, "The menu cannot be unpacked", error);
                            }
                        },
                        "robian-menu")
                .start();
    }

    private void open(File archive) {
        if (ended) return;
        if (menu == null) load(archive);
        call(show, activity);
    }

    private void load(File archive) {
        try {
            // Its libraries (Compose and others) are not the game's, which may have other versions
            // of them.
            ClassLoader loader =
                    new DexClassLoader(
                            archive.getPath(),
                            null,
                            archive.getPath() + "!/lib/" + abi(),
                            Context.class.getClassLoader());
            Class<?> type = loader.loadClass(ENTRY);
            show = type.getMethod("show", IBinder.class);
            hide = type.getMethod("hide");
            screenTurned = type.getMethod("screenTurned");
            menu =
                    type.getConstructor(Context.class, String.class)
                            .newInstance(getApplicationContext(), archive.getPath());
        } catch (ReflectiveOperationException | LinkageError error) {
            Log.e(Engine.TAG, "The menu cannot be loaded", error);
        }
    }

    private void call(Method method, Object... arguments) {
        if (menu == null) return;
        try {
            method.invoke(menu, arguments);
        } catch (ReflectiveOperationException error) {
            Log.e(Engine.TAG, "The menu failed", error);
        }
    }

    private static String abi() {
        return android.os.Process.is64Bit() ? "arm64-v8a" : "armeabi-v7a";
    }

    /** The app's APK out of this one, once for each version of it. */
    static synchronized File unpack(Context context) throws IOException {
        File folder = new File(context.getCodeCacheDir(), "robian_menu");
        File archive =
                new File(folder, Built.read(MenuService.class.getClassLoader()).menu + ".apk");
        if (archive.isFile()) return archive;
        folder.mkdirs();
        File[] old = folder.listFiles();
        if (old != null) for (File file : old) file.delete();
        File part = new File(folder, "part");
        try (InputStream input =
                        new GZIPInputStream(context.getAssets().open("robian/menu.gz"), 1 << 16);
                OutputStream output = new FileOutputStream(part)) {
            byte[] block = new byte[1 << 16];
            for (int size; (size = input.read(block)) > 0; ) output.write(block, 0, size);
        }
        // Android 14 loads no code from a file that can be written.
        if (!part.setReadOnly() || !part.renameTo(archive))
            throw new IOException("Cannot finish " + archive);
        return archive;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return link;
    }

    @Override
    public void onConfigurationChanged(Configuration configuration) {
        super.onConfigurationChanged(configuration);
        call(screenTurned);
    }

    @Override
    public void onDestroy() {
        ended = true;
        call(hide);
        super.onDestroy();
    }
}
