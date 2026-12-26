package com.yassernull.robiangameturbo.screen;

import android.app.Activity;
import android.content.Context;
import android.content.ContextWrapper;
import android.graphics.Rect;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;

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

    /**
     * The fixed size for a game's SurfaceView, or null to leave it at the view's size. Only for
     * engines that size their rendering by the surface and map touches to it (GameActivities):
     * others take touches in view pixels as their surface size. Only for a surface as large as its
     * window, once both are laid out; scaled from the view by the reduced display.
     */
    private int[] size(SurfaceView view) {
        Activity activity = activityOf(view.getContext());
        if (activity == null || !GameActivities.followsSurfaceSize(GameActivities.kind(activity)))
            return null;
        View root = view.getRootView();
        int viewWidth = view.getWidth(), viewHeight = view.getHeight();
        int rootWidth = root == null ? 0 : root.getWidth(),
                rootHeight = root == null ? 0 : root.getHeight();
        if (viewWidth <= 0 || viewHeight <= 0 || rootWidth <= 0 || rootHeight <= 0) return null;
        if (viewWidth * 20 < rootWidth * 17 || viewHeight * 20 < rootHeight * 17) return null;
        int[] reduced = profile.size(rootWidth > rootHeight != profile.width > profile.height);
        return new int[] {
            Math.max(1, Math.round((float) viewWidth * reduced[0] / rootWidth)),
            Math.max(1, Math.round((float) viewHeight * reduced[1] / rootHeight))
        };
    }

    private static Activity activityOf(Context context) {
        while (context instanceof ContextWrapper) {
            if (context instanceof Activity) return (Activity) context;
            context = ((ContextWrapper) context).getBaseContext();
        }
        return null;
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
            int[] size = size(view);
            if (size != null) request(view, holder, size, "holder");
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
            if (profile.resolution() && size != null) {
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
                        && size != null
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
