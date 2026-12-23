package rgt.embed;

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
 * Touches of games that take them from their views: scales them for a game that draws at a reduced
 * resolution. NativeActivity games read an input queue instead, which the engine hooks by itself.
 */
final class Touches implements InvocationHandler {
    private static final Set<Window> INSTALLED = Collections.newSetFromMap(new WeakHashMap<>());

    private final Window.Callback game;
    private final float[] scale = {1f, 1f};
    private boolean failed;

    private Touches(Window.Callback game) {
        this.game = game;
    }

    static void install(Activity activity) {
        Window window = activity.getWindow();
        if (window == null || window.getCallback() == null || !INSTALLED.add(window)) return;
        Touches touches = new Touches(window.getCallback());
        window.setCallback((Window.Callback) Proxy.newProxyInstance(Touches.class.getClassLoader(), new Class<?>[]{Window.Callback.class}, touches));
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] arguments) throws Throwable {
        if (failed || !"dispatchTouchEvent".equals(method.getName()) || !(arguments[0] instanceof MotionEvent)) return call(method, arguments);
        MotionEvent event = (MotionEvent) arguments[0];
        try {
            // One scale for the whole gesture, so a finger never jumps.
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) Engine.touchScale(scale);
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
            return call(method, new Object[]{scaled});
        } finally {
            scaled.recycle();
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
