package com.yassernull.robiangameturbo.screen;

import android.app.Activity;
import android.graphics.Bitmap;
import android.os.Build;
import android.os.FileObserver;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.util.Log;
import android.view.PixelCopy;
import android.view.Surface;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.lang.reflect.Field;
import java.nio.ByteBuffer;
import java.util.Map;

/**
 * A small picture of the game for the in-game menu, which runs in another process and blurs it for
 * its background. The menu writes a request, a number, into the file {@code name}.ask; the process
 * that shows the game answers with the file {@code name}: big-endian ints with the request's
 * number, the picture's width and height (0 when there is none), the part of the window it covers
 * (left, top, width and height in thousandths) and its ARGB pixels.
 */
public final class GamePicture {
    private static final String TAG = "GamePicture";
    private static final int LONG_SIDE = 160;
    private static final int HEADER = 7;

    // Android stops an observer that nothing refers to.
    private static FileObserver requests;
    private static Handler worker;

    private GamePicture() {}

    /** Answers the requests that come into {@code folder} for as long as this process runs. */
    public static synchronized void serve(String folder, String name) {
        if (requests != null || Build.VERSION.SDK_INT < 26) return;
        String asked = name + ".ask";
        // A game with no saved settings has no folder yet, and a missing one cannot be watched.
        new File(folder).mkdirs();
        requests =
                new FileObserver(folder, FileObserver.MOVED_TO) {
                    @Override
                    public void onEvent(int event, String path) {
                        if (asked.equals(path))
                            request(new File(folder, asked), new File(folder, name));
                    }
                };
        requests.startWatching();
    }

    private static synchronized void request(File asked, File answer) {
        if (worker == null) {
            HandlerThread thread = new HandlerThread("game-picture");
            thread.start();
            worker = new Handler(thread.getLooper());
        }
        // Views belong to the main thread; the copy waits for the GPU, so it does not.
        new Handler(Looper.getMainLooper())
                .post(
                        () -> {
                            Activity activity = shown();
                            // Another process of the game shows it, and answers.
                            if (activity == null) return;
                            Source source = null;
                            try {
                                source = source(activity);
                            } catch (RuntimeException error) {
                                Log.w(TAG, "The game's window cannot be read", error);
                            }
                            Source found = source;
                            worker.post(() -> take(found, asked, answer));
                        });
    }

    private static final class Source {
        Window window;
        Surface surface;
        int width, height;
        int[] part = {0, 0, 1000, 1000};
    }

    /** The resumed activity of this process, or null. */
    private static Activity shown() {
        try {
            Class<?> type = Class.forName("android.app.ActivityThread");
            Object thread = type.getMethod("currentActivityThread").invoke(null);
            Field activities = type.getDeclaredField("mActivities");
            activities.setAccessible(true);
            for (Object record : ((Map<?, ?>) activities.get(thread)).values()) {
                Field paused = record.getClass().getDeclaredField("paused");
                Field activity = record.getClass().getDeclaredField("activity");
                paused.setAccessible(true);
                activity.setAccessible(true);
                if (!paused.getBoolean(record) && activity.get(record) != null)
                    return (Activity) activity.get(record);
            }
        } catch (ReflectiveOperationException | RuntimeException error) {
            Log.w(TAG, "The game's activity is not known", error);
        }
        return null;
    }

    private static Source source(Activity activity) {
        Window window = activity.getWindow();
        View decor = window == null ? null : window.peekDecorView();
        if (decor == null || decor.getWidth() <= 0 || decor.getHeight() <= 0) return null;
        // The game does not want its window captured.
        if ((window.getAttributes().flags & WindowManager.LayoutParams.FLAG_SECURE) != 0)
            return null;
        Source source = new Source();
        source.window = window;
        source.width = decor.getWidth();
        source.height = decor.getHeight();
        SurfaceView surface = largest(decor, null);
        // A small one is a video or an advertisement in a window that is drawn itself.
        if (surface == null || 4L * area(surface) < area(decor)) return source;
        int[] at = new int[2], origin = new int[2];
        surface.getLocationInWindow(at);
        decor.getLocationInWindow(origin);
        source.part =
                new int[] {
                    1000 * (at[0] - origin[0]) / source.width,
                    1000 * (at[1] - origin[1]) / source.height,
                    1000 * surface.getWidth() / source.width,
                    1000 * surface.getHeight() / source.height
                };
        // Taken here: getHolder is hooked and may resize the surface, which only this thread may
        // do.
        source.surface = surface.getHolder().getSurface();
        source.width = surface.getWidth();
        source.height = surface.getHeight();
        return source;
    }

    private static long area(View view) {
        return (long) view.getWidth() * view.getHeight();
    }

    private static SurfaceView largest(View view, SurfaceView best) {
        if (view.getVisibility() != View.VISIBLE) return best;
        if (view instanceof SurfaceView) {
            SurfaceView surface = (SurfaceView) view;
            boolean usable = area(surface) > 0 && surface.getHolder().getSurface().isValid();
            return usable && (best == null || area(surface) > area(best)) ? surface : best;
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i)
                best = largest(group.getChildAt(i), best);
        }
        return best;
    }

    private static void take(Source source, File asked, File answer) {
        int number = number(asked);
        if (number == 0) return;
        if (source == null) {
            answer(answer, number, null, null);
            return;
        }
        Bitmap picture = small(source.width, source.height);
        PixelCopy.OnPixelCopyFinishedListener copied =
                result -> {
                    if (result != PixelCopy.SUCCESS)
                        Log.w(TAG, "No picture of the game: " + result);
                    answer(
                            answer,
                            number,
                            result == PixelCopy.SUCCESS ? picture : null,
                            source.part);
                };
        try {
            if (source.surface != null) PixelCopy.request(source.surface, picture, copied, worker);
            else PixelCopy.request(source.window, picture, copied, worker);
        } catch (RuntimeException error) {
            Log.w(TAG, "No picture of the game", error);
            answer(answer, number, null, null);
        }
    }

    static Bitmap small(int width, int height) {
        int side = Math.max(width, height);
        return Bitmap.createBitmap(
                Math.max(1, LONG_SIDE * width / side),
                Math.max(1, LONG_SIDE * height / side),
                Bitmap.Config.ARGB_8888);
    }

    // Read once and removed: a request is answered by one process.
    private static int number(File asked) {
        byte[] text = new byte[16];
        int read;
        try (FileInputStream input = new FileInputStream(asked)) {
            read = input.read(text);
        } catch (IOException gone) {
            return 0;
        }
        if (!asked.delete() || read <= 0) return 0;
        try {
            return Integer.parseInt(new String(text, 0, read).trim());
        } catch (NumberFormatException damaged) {
            return 0;
        }
    }

    static void answer(File file, int number, Bitmap picture, int[] part) {
        int width = picture == null ? 0 : picture.getWidth();
        int height = picture == null ? 0 : picture.getHeight();
        ByteBuffer out = ByteBuffer.allocate(4 * (HEADER + width * height));
        out.putInt(number).putInt(width).putInt(height);
        for (int i = 0; i < 4; ++i) out.putInt(part == null ? 0 : part[i]);
        if (picture != null) {
            int[] pixels = new int[width * height];
            picture.getPixels(pixels, 0, width, 0, 0, width, height);
            out.asIntBuffer().put(pixels);
        }
        // Renamed when it is whole.
        File whole = new File(file.getPath() + ".tmp");
        try (FileOutputStream output = new FileOutputStream(whole)) {
            output.write(out.array());
        } catch (IOException error) {
            Log.w(TAG, "The picture cannot be written", error);
            return;
        }
        if (!whole.renameTo(file)) whole.delete();
    }
}
