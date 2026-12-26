package com.yassernull.robiangameturbo.screen;

import android.graphics.Rect;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

import java.util.WeakHashMap;

final class SurfaceResolution {
    private final ScreenProfile profile;
    private final SurfaceFrameRate frameRate;
    private final ThreadLocal<Boolean> entering = new ThreadLocal<>();
    private final WeakHashMap<SurfaceView, Boolean> confirmed = new WeakHashMap<>();

    SurfaceResolution(ScreenProfile profile) {
        this.profile = profile;
        frameRate = new SurfaceFrameRate(profile.fps);
    }

    private int[] size(SurfaceView view) {
        android.view.Display display = view.getDisplay();
        int rotation = display == null ? 0 : display.getRotation();
        return profile.size((rotation & 1) != 0);
    }

    private void request(SurfaceView view, SurfaceHolder holder, int[] size, String stage) {
        holder.setFixedSize(size[0], size[1]);
        synchronized (confirmed) {
            if (!confirmed.containsKey(view)) {
                confirmed.put(view, Boolean.FALSE);
                Log.i(
                        ScreenProfile.TAG,
                        "[ScreenResolution] SurfaceView "
                                + stage
                                + " class="
                                + view.getClass().getName()
                                + " requested buffer="
                                + size[0]
                                + "x"
                                + size[1]);
            }
        }
    }

    SurfaceHolder prepare(SurfaceView view, SurfaceHolder holder, ScreenHooks.Callback callback) {
        if (holder == null || !profile.resolution() || Boolean.TRUE.equals(entering.get()))
            return holder;
        entering.set(Boolean.TRUE);
        try {
            request(view, holder, size(view), "holder");
        } catch (RuntimeException failure) {
            callback.warn(failure);
        } finally {
            entering.remove();
        }
        return holder;
    }

    Object update(ScreenHooks.Callback callback, Object[] args) throws Throwable {
        SurfaceView view = (SurfaceView) args[0];
        if (Boolean.TRUE.equals(entering.get())) return callback.invokeOriginal(args);
        entering.set(Boolean.TRUE);
        try {
            int[] size = size(view);
            SurfaceHolder holder = view.getHolder();
            if (profile.resolution()) {
                try {
                    request(view, holder, size, "update");
                } catch (RuntimeException failure) {
                    callback.warn(failure);
                }
            }
            Object result = callback.invokeOriginal(args);
            try {
                frameRate.request(view, holder);
                Rect frame = holder.getSurfaceFrame();
                if (profile.resolution()
                        && frame != null
                        && frame.width() == size[0]
                        && frame.height() == size[1]) {
                    synchronized (confirmed) {
                        if (!Boolean.TRUE.equals(confirmed.get(view))) {
                            confirmed.put(view, Boolean.TRUE);
                            Log.i(
                                    ScreenProfile.TAG,
                                    "[ScreenResolution] SurfaceView confirmed buffer="
                                            + size[0]
                                            + "x"
                                            + size[1]);
                        }
                    }
                }
            } catch (ReflectiveOperationException | RuntimeException failure) {
                callback.warn(failure);
            }
            return result;
        } finally {
            entering.remove();
        }
    }
}
