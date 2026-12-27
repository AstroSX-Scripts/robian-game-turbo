// Android's own drawing (HWUI) under the engine, in app_process: no app installed.
import android.graphics.Color;
import android.graphics.HardwareRenderer;
import android.graphics.Paint;
import android.graphics.RecordingCanvas;
import android.graphics.RenderNode;
import android.view.Surface;

public final class RenderTest {
    private static final int WIDTH = 1280, HEIGHT = 720, FRAMES = 40, FRAMES_OVER = 120;

    static native String features();

    static native Surface start(String feature, boolean overGame);

    static native float[] scene(int frame);

    static native int finish(int drawn, double seconds);

    public static void main(String[] arguments) throws Exception {
        System.load(arguments[0]);
        if (arguments.length < 2) {
            System.out.print(features());
            System.out.flush();
            Runtime.getRuntime().halt(0);
        }
        boolean overGame = arguments.length > 2; // a game draws under this UI
        Surface surface = start(arguments[1], overGame);
        HardwareRenderer renderer = new HardwareRenderer();
        RenderNode content = new RenderNode("scene");
        content.setPosition(0, 0, WIDTH, HEIGHT);
        renderer.setContentRoot(content);
        renderer.setSurface(surface);
        Paint paint = new Paint();
        paint.setAntiAlias(false); // any soft edge is then the engine's
        int drawn = 0;
        long began = System.nanoTime();
        for (int frame = 0; frame < (overGame ? FRAMES_OVER : FRAMES); frame++) {
            RecordingCanvas canvas = content.beginRecording();
            float[] rects = scene(frame);
            for (int i = 0; i < rects.length; i += 7) {
                paint.setColor(
                        Color.rgb((int) rects[i + 4], (int) rects[i + 5], (int) rects[i + 6]));
                canvas.drawRect(
                        rects[i] * WIDTH,
                        rects[i + 1] * HEIGHT,
                        rects[i + 2] * WIDTH,
                        rects[i + 3] * HEIGHT,
                        paint);
            }
            content.endRecording();
            int result =
                    renderer.createRenderRequest()
                            .setVsyncTime(System.nanoTime())
                            .setWaitForPresent(true)
                            .syncAndDraw();
            if (result != HardwareRenderer.SYNC_OK
                    && result != HardwareRenderer.SYNC_REDRAW_REQUESTED) {
                System.out.println("syncAndDraw gave " + result);
                break;
            }
            drawn++;
            Thread.sleep(overGame ? 4 : 14);
        }
        int code = finish(drawn, (System.nanoTime() - began) / 1e9);
        System.out.flush();
        // The hooks stay in the libraries: leave without tearing them down.
        Runtime.getRuntime().halt(code);
    }
}
