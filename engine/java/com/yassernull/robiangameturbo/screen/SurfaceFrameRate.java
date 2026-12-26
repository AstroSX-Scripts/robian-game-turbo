package com.yassernull.robiangameturbo.screen;

import android.os.Build;
import android.util.Log;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

import java.util.WeakHashMap;

final class SurfaceFrameRate {
    private final float rate;
    private final WeakHashMap<SurfaceView, Integer> requested = new WeakHashMap<>();

    SurfaceFrameRate(float rate) {
        this.rate = rate;
    }

    void request(SurfaceView view, SurfaceHolder holder) throws IllegalAccessException {
        if (rate <= 0 || Build.VERSION.SDK_INT < 30) return;
        Surface surface = holder.getSurface();
        if (surface == null || !surface.isValid()) return;
        Object value = ScreenProfile.get(surface, "mGenerationId");
        Integer generation = value instanceof Integer ? (Integer) value : null;
        boolean log;
        synchronized (requested) {
            if (generation != null && generation.equals(requested.get(view))) return;
            log = !requested.containsKey(view) || generation != null;
            surface.setFrameRate(rate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
            requested.put(view, generation);
        }
        if (log)
            Log.i(
                    ScreenProfile.TAG,
                    "[ScreenFPS] SurfaceView requestedHz="
                            + rate
                            + "; actual refresh depends on hardware and system policy");
    }
}
