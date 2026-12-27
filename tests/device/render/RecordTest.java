// Records a small game off screen, as screen recorders do: run by the adb shell, whose user may
// make such a display.

import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.os.IBinder;
import android.view.Surface;
import android.view.SurfaceControl;

import java.lang.reflect.Method;
import java.util.Arrays;

public final class RecordTest {
    private static final int WIDTH = 1280, HEIGHT = 720;
    // Only the test's own layer is on it: not the phone's screen, which has stack 0.
    private static final int LAYER_STACK = 7654321;

    static native Surface recorder(String profile);

    static native int play(Surface surface, String name, boolean generates);

    // As screenrecord makes it: SurfaceFlinger's own, so it stays on while the phone sleeps. It
    // goes with this process.
    private static IBinder display() throws Exception {
        Class<?> factory = Class.forName("com.android.internal.os.ClassLoaderFactory");
        ClassLoader services =
                (ClassLoader)
                        factory.getDeclaredMethod(
                                        "createClassLoader",
                                        String.class,
                                        String.class,
                                        String.class,
                                        ClassLoader.class,
                                        int.class,
                                        boolean.class,
                                        String.class)
                                .invoke(
                                        null,
                                        System.getenv("SYSTEMSERVERCLASSPATH"),
                                        null,
                                        null,
                                        ClassLoader.getSystemClassLoader(),
                                        0,
                                        true,
                                        null);
        Class<?> control = services.loadClass("com.android.server.display.DisplayControl");
        Method load = Runtime.class.getDeclaredMethod("loadLibrary0", Class.class, String.class);
        load.setAccessible(true);
        load.invoke(Runtime.getRuntime(), control, "android_servers");
        for (Method method : control.getDeclaredMethods()) {
            if (!method.getName().matches("create(Virtual)?Display")) continue;
            Class<?>[] types = method.getParameterTypes();
            if (types.length == 2 && types[1] == boolean.class)
                return (IBinder) method.invoke(null, "render-test", false);
        }
        throw new NoSuchMethodException(Arrays.toString(control.getDeclaredMethods()));
    }

    public static void main(String[] arguments) throws Exception {
        System.load(arguments[0]);
        Surface recorder = recorder(arguments[2].replace(',', '\n'));
        IBinder display = display();
        SurfaceControl layer =
                new SurfaceControl.Builder()
                        .setName("render-test game")
                        .setBufferSize(WIDTH, HEIGHT)
                        .setFormat(PixelFormat.RGBA_8888)
                        .build();
        SurfaceControl.Transaction show = new SurfaceControl.Transaction();
        Class<?> transaction = SurfaceControl.Transaction.class;
        Rect all = new Rect(0, 0, WIDTH, HEIGHT);
        transaction
                .getMethod("setDisplaySurface", IBinder.class, Surface.class)
                .invoke(show, display, recorder);
        transaction
                .getMethod("setDisplayLayerStack", IBinder.class, int.class)
                .invoke(show, display, LAYER_STACK);
        transaction
                .getMethod("setDisplayProjection", IBinder.class, int.class, Rect.class, Rect.class)
                .invoke(show, display, 0, all, all);
        transaction
                .getMethod("setLayerStack", SurfaceControl.class, int.class)
                .invoke(show, layer, LAYER_STACK);
        show.setLayer(layer, 1).setVisibility(layer, true).apply();
        // What a window's surface is since Android 12.
        Class<?> queue = Class.forName("android.graphics.BLASTBufferQueue");
        Object buffers =
                queue.getConstructor(
                                String.class, SurfaceControl.class, int.class, int.class, int.class)
                        .newInstance("render-test", layer, WIDTH, HEIGHT, PixelFormat.RGBA_8888);
        Surface game = (Surface) queue.getMethod("createSurface").invoke(buffers);
        int code = play(game, arguments[1], !arguments[2].isEmpty());
        System.out.flush();
        Runtime.getRuntime().halt(code);
    }
}
