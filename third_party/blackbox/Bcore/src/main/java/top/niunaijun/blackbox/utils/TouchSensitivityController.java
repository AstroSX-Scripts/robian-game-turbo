package top.niunaijun.blackbox.utils;

import android.app.Activity;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.Window;

import top.niunaijun.blackbox.BlackBoxCore;
import top.niunaijun.blackbox.app.BActivityThread;
import top.niunaijun.blackbox.core.NativeCore;

import java.io.File;
import java.io.FileInputStream;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.HashMap;
import java.util.Map;
import java.util.Properties;

/** Applies the per-game swipe multiplier to touch events in virtual app windows. */
public final class TouchSensitivityController {
    private static final String TAG = "TouchSensitivity";
    private static final String SETTING_KEY = "VIRTUAL_TOUCH_SENSITIVITY";
    private static final int TOUCH_DOWN = 0;
    private static final int TOUCH_MOVE = 1;
    private static final int TOUCH_UP = 2;

    private TouchSensitivityController() {
    }

    public static void install(Activity activity) {
        try {
            String packageName = BActivityThread.getAppPackageName();
            if (packageName == null || BActivityThread.getAppConfig() == null) return;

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
        private final Map<Integer, PointerState> pointers = new HashMap<>();
        private int gestureAdjustment;
        private float gestureScale = 1f;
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
            if (!"dispatchTouchEvent".equals(method.getName()) || args == null || args.length != 1 ||
                    !(args[0] instanceof MotionEvent)) {
                return invokeCallback(method, args);
            }

            MotionEvent event = (MotionEvent) args[0];
            followTouches(event);
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                gestureAdjustment = logAdjustment(parseAdjustment(readSettings().getProperty(SETTING_KEY)));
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

        private float[] gestureSpace;
        private boolean loggedSpace;
        private boolean followFailed;

        /** Hands the touches to frame generation, which can follow the finger. */
        private void followTouches(MotionEvent event) {
            if (followFailed) return;
            try {
                float width = touchWidth();
                int action = event.getActionMasked(), changed = event.getActionIndex();
                if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_CANCEL) {
                    NativeCore.virtualTouched(TOUCH_UP, -1, 0f, 0f, 0L);
                }
                if (action == MotionEvent.ACTION_MOVE) {
                    int history = event.getHistorySize();
                    for (int h = 0; h <= history; h++) {
                        long time = h < history ? event.getHistoricalEventTime(h) : event.getEventTime();
                        for (int i = 0; i < event.getPointerCount(); i++) {
                            float x = h < history ? event.getHistoricalX(i, h) : event.getX(i);
                            float y = h < history ? event.getHistoricalY(i, h) : event.getY(i);
                            NativeCore.virtualTouched(TOUCH_MOVE, event.getPointerId(i), x / width, y / width, time * 1000000L);
                        }
                    }
                    return;
                }
                boolean down = action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN;
                if (!down && action != MotionEvent.ACTION_UP && action != MotionEvent.ACTION_POINTER_UP) return;
                NativeCore.virtualTouched(down ? TOUCH_DOWN : TOUCH_UP, event.getPointerId(changed), event.getX(changed) / width,
                        event.getY(changed) / width, event.getEventTime() * 1000000L);
            } catch (Throwable error) {
                followFailed = true;
                android.util.Log.w(TAG, "Frame generation cannot follow the finger", error);
            }
        }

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
            int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                pointers.clear();
                gestureScale = 1f + gestureAdjustment / 10f;
                loggedTransform = false;
                addPointer(event, event.getActionIndex(), 1f);
                updatePointerScales(event);
            } else if (action == MotionEvent.ACTION_POINTER_DOWN) {
                addPointer(event, event.getActionIndex(), 1f);
            }

            boolean pointerScalesChanged = action == MotionEvent.ACTION_POINTER_DOWN &&
                    updatePointerScales(event);

            boolean shouldTransform = hasScaledPointer(event) &&
                    (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_POINTER_DOWN ||
                            action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_UP ||
                            action == MotionEvent.ACTION_CANCEL) ||
                    pointerScalesChanged;
            boolean finishGesture = action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL;
            MotionEvent adjusted = null;
            try {
                if (!shouldTransform) return invokeCallback(method, args);

                adjusted = transformPointers(event);
                Object[] adjustedArgs = args.clone();
                adjustedArgs[0] = adjusted;
                if (!loggedTransform) {
                    android.util.Log.i(TAG, "applied package=" + packageName + " adjustment=" + gestureAdjustment +
                            " scale=" + gestureScale +
                            " pointerCount=" + event.getPointerCount());
                    loggedTransform = true;
                }
                return invokeCallback(method, adjustedArgs);
            } finally {
                if (adjusted != null) adjusted.recycle();
                if (action == MotionEvent.ACTION_POINTER_UP) {
                    int pointerId = event.getPointerId(event.getActionIndex());
                    pointers.remove(pointerId);
                    updatePointerScales(event);
                } else if (finishGesture) {
                    pointers.clear();
                }
            }
        }

        private void addPointer(MotionEvent event, int index, float sensitivity) {
            int id = event.getPointerId(index);
            pointers.put(id, new PointerState(event.getX(index), event.getY(index), sensitivity));
        }

        /**
         * Keeps the left half neutral for movement controls. If two or more fingers are on
         * the right half, treat them as a pinch and leave the complete gesture unchanged.
         * Re-anchoring at the current transformed position makes mode changes continuous.
         */
        private boolean updatePointerScales(MotionEvent event) {
            float midpoint = touchWidth() * .5f;
            int rightSidePointers = 0;
            for (PointerState pointer : pointers.values()) {
                if (pointer.anchorX >= midpoint) rightSidePointers++;
            }
            boolean pinch = rightSidePointers > 1;
            boolean changed = false;

            for (int index = 0; index < event.getPointerCount(); index++) {
                int id = event.getPointerId(index);
                PointerState pointer = pointers.get(id);
                if (pointer == null) continue;
                float newSensitivity = !pinch && pointer.anchorX >= midpoint ? gestureScale : 1f;
                changed |= pointer.sensitivity != newSensitivity;
                pointer.reanchor(event.getX(index), event.getY(index), newSensitivity);
            }
            return changed;
        }

        private int touchWidth() {
            Window window = activity.getWindow();
            int width = window == null ? 0 : window.getDecorView().getWidth();
            return width > 0 ? width : activity.getResources().getDisplayMetrics().widthPixels;
        }

        private boolean hasScaledPointer(MotionEvent event) {
            for (int index = 0; index < event.getPointerCount(); index++) {
                PointerState pointer = pointers.get(event.getPointerId(index));
                if (pointer != null && pointer.sensitivity != 1f) return true;
            }
            return false;
        }

        private MotionEvent transformPointers(MotionEvent event) {
            int count = event.getPointerCount();
            MotionEvent.PointerProperties[] properties = new MotionEvent.PointerProperties[count];
            for (int index = 0; index < count; index++) {
                properties[index] = new MotionEvent.PointerProperties();
                event.getPointerProperties(index, properties[index]);
            }

            int historySize = event.getHistorySize();
            long firstEventTime = historySize == 0 ? event.getEventTime() : event.getHistoricalEventTime(0);
            MotionEvent.PointerCoords[] firstSample = pointerCoords(event, properties,
                    historySize == 0 ? -1 : 0);
            MotionEvent adjusted = MotionEvent.obtain(
                    event.getDownTime(), firstEventTime, event.getAction(), count, properties, firstSample,
                    event.getMetaState(), event.getButtonState(), event.getXPrecision(), event.getYPrecision(),
                    event.getDeviceId(), event.getEdgeFlags(), event.getSource(), event.getFlags());

            for (int history = 1; history < historySize; history++) {
                adjusted.addBatch(event.getHistoricalEventTime(history),
                        pointerCoords(event, properties, history), event.getMetaState());
            }
            if (historySize > 0) {
                adjusted.addBatch(event.getEventTime(), pointerCoords(event, properties, -1), event.getMetaState());
            }
            return adjusted;
        }

        private MotionEvent.PointerCoords[] pointerCoords(MotionEvent event,
                MotionEvent.PointerProperties[] properties, int history) {
            MotionEvent.PointerCoords[] coordinates = new MotionEvent.PointerCoords[properties.length];
            for (int index = 0; index < properties.length; index++) {
                MotionEvent.PointerCoords coords = new MotionEvent.PointerCoords();
                if (history < 0) {
                    event.getPointerCoords(index, coords);
                } else {
                    event.getHistoricalPointerCoords(index, history, coords);
                }
                PointerState pointer = pointers.get(properties[index].id);
                if (pointer != null && pointer.sensitivity != 1f) {
                    coords.x = pointer.transformedX(coords.x);
                    coords.y = pointer.transformedY(coords.y);
                }
                coordinates[index] = coords;
            }
            return coordinates;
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

        private static int parseAdjustment(String value) {
            if (value == null) return 0;
            try {
                // Older builds persisted a multiplier such as "1.00". Translate it to
                // the new signed adjustment where 0 keeps the original touch speed.
                int adjustment;
                if (value.indexOf('.') >= 0) {
                    float oldMultiplier = Float.parseFloat(value);
                    if (Float.isNaN(oldMultiplier) || Float.isInfinite(oldMultiplier)) return 0;
                    adjustment = Math.round((oldMultiplier - 1f) * 10f);
                } else {
                    adjustment = Integer.parseInt(value.trim());
                }
                return Math.max(-5, Math.min(10, adjustment));
            } catch (NumberFormatException ignored) {
                return 0;
            }
        }
    }

    private static final class PointerState {
        float anchorX;
        float anchorY;
        float outputAnchorX;
        float outputAnchorY;
        float sensitivity;

        PointerState(float x, float y, float sensitivity) {
            anchorX = x;
            anchorY = y;
            outputAnchorX = x;
            outputAnchorY = y;
            this.sensitivity = sensitivity;
        }

        void reanchor(float x, float y, float newSensitivity) {
            outputAnchorX = transformedX(x);
            outputAnchorY = transformedY(y);
            anchorX = x;
            anchorY = y;
            sensitivity = newSensitivity;
        }

        float transformedX(float x) {
            return outputAnchorX + (x - anchorX) * sensitivity;
        }

        float transformedY(float y) {
            return outputAnchorY + (y - anchorY) * sensitivity;
        }
    }
}
