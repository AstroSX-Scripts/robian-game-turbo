// Touches of a NativeActivity game under the engine, in app_process: no app installed.
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.InputQueue;
import android.view.MotionEvent;

import java.lang.reflect.Constructor;
import java.lang.reflect.Method;

public final class TouchTest {
    private static final int WIDTH = 1280, HEIGHT = 720;

    /** x, y, and the x, y it came from, of each finger, as parts of the window. */
    static native float[] fingers();

    /**
     * Runs one game and reads the queue as it does; 0 when every finger landed where it was put.
     */
    static native int run(InputQueue queue, String game, String feature);

    public static void main(String[] arguments) throws Exception {
        System.load(arguments[0]);
        Looper.prepareMainLooper();
        Constructor<InputQueue> made = InputQueue.class.getDeclaredConstructor();
        made.setAccessible(true);
        InputQueue queue = made.newInstance();
        float[] fingers = fingers();
        for (int i = 0; i < fingers.length; i += 4)
            send(queue, touch(fingers, i, (i + 4) % fingers.length));
        MotionEvent stick = MotionEvent.obtain(1, 1, MotionEvent.ACTION_MOVE, .5f, -1, 0);
        stick.setSource(InputDevice.SOURCE_JOYSTICK);
        send(queue, stick);
        int code = run(queue, arguments[1], arguments[2]);
        System.out.flush();
        // The hooks stay in the libraries: leave without tearing them down.
        Runtime.getRuntime().halt(code);
    }

    private static MotionEvent touch(float[] fingers, int first, int second) {
        MotionEvent.PointerProperties[] ids = {
            new MotionEvent.PointerProperties(), new MotionEvent.PointerProperties()
        };
        ids[1].id = 1;
        MotionEvent event =
                MotionEvent.obtain(
                        1,
                        1,
                        MotionEvent.ACTION_MOVE,
                        2,
                        ids,
                        at(fingers, first + 2, second + 2),
                        0,
                        0,
                        1,
                        1,
                        0,
                        0,
                        InputDevice.SOURCE_TOUCHSCREEN,
                        0);
        event.addBatch(2, at(fingers, first, second), 0);
        return event;
    }

    private static MotionEvent.PointerCoords[] at(float[] fingers, int first, int second) {
        MotionEvent.PointerCoords[] both = {
            new MotionEvent.PointerCoords(), new MotionEvent.PointerCoords()
        };
        int[] from = {first, second};
        for (int i = 0; i < 2; i++) {
            both[i].x = fingers[from[i]] * WIDTH;
            both[i].y = fingers[from[i] + 1] * HEIGHT;
            both[i].pressure = 1;
        }
        return both;
    }

    private static void send(InputQueue queue, InputEvent event) throws Exception {
        for (Method method : InputQueue.class.getDeclaredMethods()) {
            if (!method.getName().equals("sendInputEvent")) continue;
            method.setAccessible(true);
            Class<?>[] types = method.getParameterTypes();
            Object[] values = new Object[types.length];
            values[0] = event;
            for (int i = 1; i < types.length; i++)
                values[i] =
                        types[i] == boolean.class
                                ? (Object) false
                                : types[i] == Handler.class ? new Handler() : null;
            method.invoke(queue, values);
            return;
        }
        throw new NoSuchMethodException("InputQueue.sendInputEvent");
    }
}
