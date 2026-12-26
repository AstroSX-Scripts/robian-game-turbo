import android.view.SurfaceView;

import io.github.rtxzygisk.SurfaceResolutionHook;

public final class SurfaceResolutionHookTest {
    private static void check(boolean value) {
        if (!value) throw new AssertionError();
    }

    public static void main(String[] ignored) throws Throwable {
        SurfaceResolutionHook callback = new SurfaceResolutionHook();
        callback.bindBackup(SurfaceView.class.getDeclaredMethod("updateSurface"));
        SurfaceView view = new SurfaceView();
        check(callback.callback(new Object[] {view}) == null);
        check(view.originalCalls == 1);
        check(view.getHolder().getSurfaceFrame().width() == 100);
        check(view.getHolder().getSurfaceFrame().height() == 100);
        check(view.layoutWidth == 1080 && view.layoutHeight == 1920);

        // App resets its requested size; the next update still uses 100x100.
        view.requestedWidth = 1920;
        view.requestedHeight = 1080;
        callback.callback(new Object[] {view});
        check(view.originalCalls == 2);
        check(view.requestedWidth == 100 && view.requestedHeight == 100);

        // A failed resize must still call the original rendering method.
        SurfaceView rejectsResize = new SurfaceView();
        rejectsResize.rejectResize = true;
        callback.callback(new Object[] {rejectsResize});
        check(rejectsResize.originalCalls == 1);
        check(rejectsResize.getHolder().getSurfaceFrame().width() == 1080);

        RuntimeException originalError = new IllegalArgumentException("original failure");
        view.originalFailure = originalError;
        try {
            callback.callback(new Object[] {view});
            throw new AssertionError("original exception was swallowed");
        } catch (RuntimeException caught) {
            check(caught == originalError);
        }
        view.originalFailure = null;
        callback.callback(new Object[] {view});
        check(view.originalCalls == 4); // exception cleanup did not leave a reentry flag
        System.out.println(
                "PASS: 100x100 buffer, unchanged layout, repeated updates, original call/error and"
                    + " resize-failure fallback");
    }
}
