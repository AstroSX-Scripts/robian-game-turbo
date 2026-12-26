package top.niunaijun.blackbox.utils;

import android.app.Activity;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.Window;

import com.yassernull.robiangameturbo.screen.TouchSensitivity;
import com.yassernull.robiangameturbo.screen.UnbufferedTouches;

import top.niunaijun.blackbox.BlackBoxCore;
import top.niunaijun.blackbox.app.BActivityThread;
import top.niunaijun.blackbox.core.GameSwitch;

import java.io.File;
import java.io.FileInputStream;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Properties;

/** Applies the per-game swipe multiplier and low latency to touch events in virtual app windows. */
public final class TouchSensitivityController {
    private static final String TAG = "TouchSensitivity";
    private static final String LOW_LATENCY_KEY = "VIRTUAL_LOW_LATENCY";

    private TouchSensitivityController() {
    }

    public static void install(Activity activity) {
        try {
            String packageName = BActivityThread.getAppPackageName();
            if (packageName == null || BActivityThread.getAppConfig() == null) return;
            if (GameSwitch.isOff(GameSwitch.TOUCHES)) return;

            Window window = activity.getWindow();
            Window.Callback callback = window == null ? null : window.getCallback();
            if (callback == null) return;
            if (Proxy.isProxyClass(callback.getClass()) &&
                    Proxy.getInvocationHandler(callback) instanceof TouchCallback) return;

            TouchCallback handler = new TouchCallback(activity, callback, packageName);
            Window.Callback proxy = (Window.Callback) Proxy.newProxyInstance(
                    TouchSensitivityController.class.getClassLoader(),
                    new Class<?>[]{Window.Callback.class},
                    handler);
            window.setCallback(proxy);
            android.util.Log.i(TAG, "installed package=" + packageName + " activity=" + activity.getClass().getName());
        } catch (RuntimeException error) {
            android.util.Log.w(TAG, "Could not install the virtual touch sensitivity handler", error);
        }
    }

    private static final class TouchCallback implements InvocationHandler {
        private final Activity activity;
        private final Window.Callback callback;
        private final String packageName;
        private final TouchSensitivity sensitivity = new TouchSensitivity();
        private final UnbufferedTouches unbuffered = new UnbufferedTouches();
        private int gestureAdjustment;
        private int lastLoggedAdjustment = Integer.MIN_VALUE;
        private boolean loggedTransform;
        private boolean loggedSpaces;

        TouchCallback(Activity activity, Window.Callback callback, String packageName) {
            this.activity = activity;
            this.callback = callback;
            this.packageName = packageName;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            if ("onWindowFocusChanged".equals(method.getName()) && Boolean.TRUE.equals(args[0])) applyLowLatency(readSettings(), null);
            if (!"dispatchTouchEvent".equals(method.getName()) || args == null || args.length != 1 ||
                    !(args[0] instanceof MotionEvent)) {
                return invokeCallback(method, args);
            }

            MotionEvent event = (MotionEvent) args[0];
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                Properties settings = readSettings();
                applyLowLatency(settings, event);
                gestureAdjustment = logAdjustment(TouchSensitivity.adjustment(settings.getProperty(TouchSensitivity.KEY)));
                logSpaces(event);
                Window window = activity.getWindow();
                gestureSpace = top.niunaijun.blackbox.core.VirtualScreen.javaTouchSpace(
                        window == null ? null : window.peekDecorView());
                if (gestureSpace != null && !loggedSpace) {
                    loggedSpace = true;
                    android.util.Log.i("VirtualDiag", "Touch space: Java view input scaled " + gestureSpace[2] + " x "
                            + gestureSpace[3] + " into the game's surface (from " + event.getX() + "," + event.getY() + ")");
                }
            }
            if (gestureSpace == null) return handle(method, args, event);
            // One mapping for the whole gesture, so a pointer never jumps.
            MotionEvent scaled = MotionEvent.obtain(event);
            try {
                android.graphics.Matrix matrix = new android.graphics.Matrix();
                matrix.setScale(gestureSpace[2], gestureSpace[3], gestureSpace[0], gestureSpace[1]);
                scaled.transform(matrix);
                Object[] scaledArgs = args.clone();
                scaledArgs[0] = scaled;
                return handle(method, scaledArgs, scaled);
            } finally {
                scaled.recycle();
            }
        }

        private void applyLowLatency(Properties settings, MotionEvent first) {
            boolean on = Boolean.parseBoolean(settings.getProperty(LOW_LATENCY_KEY));
            if (unbuffered.apply(activity.getWindow(), first, on))
                android.util.Log.i("VirtualDiag", "Touches reach the game " + (on ? "as they come" : "once for each display frame"));
        }

        private float[] gestureSpace;
        private boolean loggedSpace;

        /** Once per Activity: the sizes a touch can be measured against, to diagnose games. */
        private void logSpaces(MotionEvent event) {
            if (loggedSpaces) return;
            loggedSpaces = true;
            Window window = activity.getWindow();
            android.view.View decor = window == null ? null : window.peekDecorView();
            android.util.DisplayMetrics metrics = activity.getResources().getDisplayMetrics();
            android.util.Log.i("VirtualDiag", "Input path: Java views first touch package=" + packageName +
                    " window=" + (decor == null ? 0 : decor.getWidth()) + "x" + (decor == null ? 0 : decor.getHeight()) +
                    " display=" + metrics.widthPixels + "x" + metrics.heightPixels +
                    " first=" + Math.round(event.getX()) + "," + Math.round(event.getY()) +
                    " raw=" + Math.round(event.getRawX()) + "," + Math.round(event.getRawY()) +
                    " activity=" + activity.getClass().getName() +
                    " surfaces:" + top.niunaijun.blackbox.core.VirtualScreen.surfacesOf(decor));
        }

        private Object handle(Method method, Object[] args, MotionEvent event) throws Throwable {
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) loggedTransform = false;
            int width = touchWidth();
            MotionEvent adjusted = sensitivity.adjust(event, gestureAdjustment, width);
            try {
                if (adjusted == null) return invokeCallback(method, args);
                Object[] adjustedArgs = args.clone();
                adjustedArgs[0] = adjusted;
                if (!loggedTransform) {
                    android.util.Log.i(TAG, "applied package=" + packageName + " adjustment=" + gestureAdjustment +
                            " scale=" + sensitivity.gestureScale() +
                            " pointerCount=" + event.getPointerCount());
                    loggedTransform = true;
                }
                return invokeCallback(method, adjustedArgs);
            } finally {
                if (adjusted != null) adjusted.recycle();
                sensitivity.done(event, width);
            }
        }

        private int touchWidth() {
            Window window = activity.getWindow();
            int width = window == null ? 0 : window.getDecorView().getWidth();
            return width > 0 ? width : activity.getResources().getDisplayMetrics().widthPixels;
        }

        private Object invokeCallback(Method method, Object[] args) throws Throwable {
            try {
                return method.invoke(callback, args);
            } catch (InvocationTargetException error) {
                throw error.getCause();
            }
        }

        private Properties readSettings() {
            File config = new File(new File(BlackBoxCore.getContext().getFilesDir(), "config"), packageName);
            Properties properties = new Properties();
            try (FileInputStream input = new FileInputStream(config)) {
                properties.load(input);
            } catch (Exception ignored) {
                // A missing or unreadable file keeps the defaults.
            }
            return properties;
        }

        private int logAdjustment(int adjustment) {
            if (lastLoggedAdjustment != adjustment) {
                android.util.Log.i(TAG, "configured package=" + packageName + " adjustment=" + adjustment +
                        " scale=" + (1f + adjustment / 10f));
                lastLoggedAdjustment = adjustment;
            }
            return adjustment;
        }
    }
}
