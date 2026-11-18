package io.github.rtxzygisk;

import android.graphics.Rect;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.WeakHashMap;

/** Callback for SurfaceView.updateSurface in the selected app process only. */
public final class SurfaceResolutionHook {
    private static final String TAG = "RTX_SPOOF_ZN";
    public static final int WIDTH = 100;
    public static final int HEIGHT = 100;
    private Method original;
    private final ThreadLocal<Boolean> entering = new ThreadLocal<>();
    private final WeakHashMap<SurfaceView, Boolean> confirmed = new WeakHashMap<>();

    public void bindBackup(Method backup) {
        backup.setAccessible(true);
        original = backup;
    }

    // LSPlant requires this exact Object(Object[]) callback signature.
    public Object callback(Object[] args) throws Throwable {
        SurfaceView view = (SurfaceView) args[0];
        if (Boolean.TRUE.equals(entering.get())) return invokeOriginal(view);
        entering.set(Boolean.TRUE);
        try {
            SurfaceHolder holder = view.getHolder();
            try {
                // This changes the buffer, not the View's layout or window size.
                // SurfaceView's setter is a no-op when already fixed to 100x100.
                holder.setFixedSize(WIDTH, HEIGHT);
                synchronized (confirmed) {
                    if (!confirmed.containsKey(view)) {
                        confirmed.put(view, Boolean.FALSE);
                        Log.i(TAG, "[SurfaceView] requested buffer=100x100");
                    }
                }
            } catch (RuntimeException failure) {
                // A failure to resize must not suppress the original render path.
                Log.e(TAG, "[SurfaceView] setFixedSize failed", failure);
            }
            Object result = invokeOriginal(view);
            Rect frame = holder.getSurfaceFrame();
            if (frame != null && frame.width() == WIDTH && frame.height() == HEIGHT) {
                synchronized (confirmed) {
                    if (!Boolean.TRUE.equals(confirmed.get(view))) {
                        confirmed.put(view, Boolean.TRUE);
                        Log.i(TAG, "[SurfaceView] confirmed buffer frame=100x100");
                    }
                }
            }
            return result;
        } finally {
            entering.remove();
        }
    }

    private Object invokeOriginal(SurfaceView view) throws Throwable {
        try {
            return original.invoke(view);
        } catch (InvocationTargetException failure) {
            throw failure.getCause();
        }
    }
}
