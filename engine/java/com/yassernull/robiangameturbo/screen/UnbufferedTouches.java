package com.yassernull.robiangameturbo.screen;

import android.os.Build;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;

/**
 * Low latency: a window's touches reach the game as they come, not in one batch for each display
 * frame.
 */
public final class UnbufferedTouches {
    private View asking;

    /**
     * Call when the window gets the focus, and with a gesture's first touch, as the setting may
     * have changed since. Returns whether this changed how the window gets its touches.
     */
    public boolean apply(Window window, MotionEvent first, boolean on) {
        View view = window == null ? null : window.peekDecorView();
        if (view == null) return false;
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            // For one gesture. Games that read an input queue have no touch to ask with.
            if (on && first != null) view.requestUnbufferedDispatch(first);
            return false;
        }
        if (on ? asking != null && asking.isAttachedToWindow() : asking == null) return false;
        if (asking != null) asking.requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_NONE);
        asking = on ? firstWithoutChildren(view) : null;
        if (on) asking.requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_POINTER);
        return true;
    }

    /**
     * A group drops its own request when the focus moves inside it, and then has only its
     * children's.
     */
    private static View firstWithoutChildren(View view) {
        while (view instanceof ViewGroup && ((ViewGroup) view).getChildCount() > 0)
            view = ((ViewGroup) view).getChildAt(0);
        return view;
    }
}
