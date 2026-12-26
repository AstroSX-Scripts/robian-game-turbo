package com.yassernull.robiangameturbo.screen;

import android.graphics.Rect;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;

/** How a touch in window pixels maps into a Java-surface game's screen. */
public final class TouchSpace {
    private TouchSpace() {}

    /**
     * The mapping for a window, or null to leave its touches. A game that learns its screen from
     * its SurfaceView (surfaceChanged) and was given a surface smaller than the view (a fixed size:
     * ours or the engine's after the native window was reduced) takes touches as if they were in
     * that size. Only when the native side saw the game draw at the reduced size ({@code drawn},
     * the engine's touch scale): a game shown a screen-sized SurfaceView maps its touches itself.
     * Returns {pivotX, pivotY, scaleX, scaleY} in window pixels.
     */
    public static float[] of(View decor, float[] drawn) {
        if (decor == null || decor.getWidth() <= 0 || decor.getHeight() <= 0) return null;
        if (drawn == null || drawn.length < 2 || (drawn[0] == 1f && drawn[1] == 1f)) return null;
        SurfaceView surface = gameSurface(decor, decor);
        if (surface == null) return null;
        Rect frame = surface.getHolder().getSurfaceFrame();
        int viewWidth = surface.getWidth(), viewHeight = surface.getHeight();
        if (frame.width() <= 0
                || frame.height() <= 0
                || frame.width() + 2 >= viewWidth && frame.height() + 2 >= viewHeight) return null;
        int[] location = new int[2];
        surface.getLocationInWindow(location);
        return new float[] {
            location[0],
            location[1],
            (float) frame.width() / viewWidth,
            (float) frame.height() / viewHeight
        };
    }

    /** The visible SurfaceView that covers the window, or null. */
    public static SurfaceView gameSurface(View view, View decor) {
        if (view instanceof SurfaceView
                && view.getVisibility() == View.VISIBLE
                && view.getWidth() * 20 >= decor.getWidth() * 17
                && view.getHeight() * 20 >= decor.getHeight() * 17) return (SurfaceView) view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) {
                SurfaceView found = gameSurface(group.getChildAt(i), decor);
                if (found != null) return found;
            }
        }
        return null;
    }
}
