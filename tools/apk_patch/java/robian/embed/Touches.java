package robian.embed;

import android.app.Activity;
import android.graphics.Matrix;
import android.util.Log;
import android.view.MotionEvent;
import android.view.Window;

import com.yassernull.robiangameturbo.screen.UnbufferedTouches;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Collections;
import java.util.Set;
import java.util.WeakHashMap;

/**
 * Touches of games that take them from their views: scales them for a game that draws at a reduced
 * resolution. NativeActivity games read an input queue instead, which the engine hooks by itself.
 * With low latency both get each touch as it comes.
 */
final class Touches implements InvocationHandler {
    private static final Set<Window> INSTALLED = Collections.newSetFromMap(new WeakHashMap<>());

    private final Window window;
    private final Window.Callback game;
    private final UnbufferedTouches unbuffered = new UnbufferedTouches();
    private final float[] scale = {1f, 1f};
    private boolean failed;

    private Touches(Window window) {
        this.window = window;
        game = window.getCallback();
    }

    static void install(Activity activity) {
        Window window = activity.getWindow();
        if (window == null || window.getCallback() == null || !INSTALLED.add(window)) return;
        Touches touches = new Touches(window);
        window.setCallback(
                (Window.Callback)
                        Proxy.newProxyInstance(
                                Touches.class.getClassLoader(),
                                new Class<?>[] {Window.Callback.class},
                                touches));
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] arguments) throws Throwable {
        if ("onWindowFocusChanged".equals(method.getName()) && Boolean.TRUE.equals(arguments[0]))
            applyLowLatency(null);
        if (failed
                || !"dispatchTouchEvent".equals(method.getName())
                || !(arguments[0] instanceof MotionEvent)) return call(method, arguments);
        MotionEvent event = (MotionEvent) arguments[0];
        boolean first = event.getActionMasked() == MotionEvent.ACTION_DOWN;
        if (first) applyLowLatency(event);
        try {
            // One scale for the whole gesture, so a finger never jumps.
            if (first) Engine.touchScale(scale);
        } catch (Throwable error) {
            failed = true;
            Log.w(Engine.TAG, "Touches are not scaled", error);
        }
        if (scale[0] == 1f && scale[1] == 1f) return call(method, arguments);
        MotionEvent scaled = MotionEvent.obtain(event);
        try {
            Matrix matrix = new Matrix();
            matrix.setScale(scale[0], scale[1]);
            scaled.transform(matrix);
            return call(method, new Object[] {scaled});
        } finally {
            scaled.recycle();
        }
    }

    private void applyLowLatency(MotionEvent first) {
        try {
            boolean on = Engine.lowLatency();
            if (unbuffered.apply(window, first, on))
                Log.i(
                        Engine.TAG,
                        "Touches reach the game "
                                + (on ? "as they come" : "once for each display frame"));
        } catch (Throwable error) {
            Log.w(Engine.TAG, "Touches stay as Android sends them", error);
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
