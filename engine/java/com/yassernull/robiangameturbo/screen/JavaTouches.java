package com.yassernull.robiangameturbo.screen;

import android.app.Activity;
import android.graphics.Matrix;
import android.util.Log;
import android.view.MotionEvent;
import android.view.Window;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Collections;
import java.util.Set;
import java.util.WeakHashMap;

/**
 * Touches of games that take them from their views, for the hosts that hook Java with ScreenHooks
 * (the Magisk module and the patched game): mapped into a smaller game surface (TouchSpace), and
 * with low latency each touch as it comes. NativeActivity games read an input queue instead, which
 * the engine hooks by itself.
 */
final class JavaTouches implements InvocationHandler {
    private static final Set<Window> INSTALLED = Collections.newSetFromMap(new WeakHashMap<>());

    private final Window window;
    private final Window.Callback game;
    private final UnbufferedTouches unbuffered = new UnbufferedTouches();
    private float[] space;
    private boolean loggedSpace, failed;

    private JavaTouches(Window window) {
        this.window = window;
        game = window.getCallback();
    }

    static void install(Activity activity) {
        Window window = activity.getWindow();
        if (window == null || window.getCallback() == null) return;
        synchronized (INSTALLED) {
            if (!INSTALLED.add(window)) return;
        }
        window.setCallback(
                (Window.Callback)
                        Proxy.newProxyInstance(
                                JavaTouches.class.getClassLoader(),
                                new Class<?>[] {Window.Callback.class},
                                new JavaTouches(window)));
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] arguments) throws Throwable {
        if ("onWindowFocusChanged".equals(method.getName()) && Boolean.TRUE.equals(arguments[0]))
            applyLowLatency(null);
        if (failed
                || !"dispatchTouchEvent".equals(method.getName())
                || !(arguments[0] instanceof MotionEvent)) return call(method, arguments);
        MotionEvent event = (MotionEvent) arguments[0];
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            applyLowLatency(event);
            // One mapping for the whole gesture, so a finger never jumps.
            try {
                float[] drawn = new float[2];
                ScreenHooks.touchScale(drawn);
                space = TouchSpace.of(window.peekDecorView(), drawn);
            } catch (Throwable error) {
                failed = true;
                space = null;
                Log.w(GameActivities.TAG, "Touches are not mapped", error);
            }
            if (space != null && !loggedSpace) {
                loggedSpace = true;
                Log.i(
                        GameActivities.TAG,
                        "Touch space: Java view input scaled "
                                + space[2]
                                + " x "
                                + space[3]
                                + " into the game's surface");
            }
        }
        if (space == null) return call(method, arguments);
        MotionEvent scaled = MotionEvent.obtain(event);
        try {
            Matrix matrix = new Matrix();
            matrix.setScale(space[2], space[3], space[0], space[1]);
            scaled.transform(matrix);
            return call(method, new Object[] {scaled});
        } finally {
            scaled.recycle();
        }
    }

    private void applyLowLatency(MotionEvent first) {
        try {
            boolean on = ScreenHooks.lowLatency();
            if (unbuffered.apply(window, first, on))
                Log.i(
                        GameActivities.TAG,
                        "Touches reach the game "
                                + (on ? "as they come" : "once for each display frame"));
        } catch (Throwable error) {
            Log.w(GameActivities.TAG, "Touches stay as Android sends them", error);
        }
    }

    private Object call(Method method, Object[] arguments) throws Throwable {
        try {
            return method.invoke(game, arguments);
        } catch (InvocationTargetException error) {
            throw error.getCause();
        }
    }
}
