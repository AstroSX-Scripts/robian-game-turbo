package android.view;

import android.graphics.Rect;

/** Model buffer resize/original-update behavior without an Android runtime. */
public final class SurfaceView {
    public int layoutWidth = 1080;
    public int layoutHeight = 1920;
    public int requestedWidth = -1;
    public int requestedHeight = -1;
    public int originalCalls;
    public boolean rejectResize;
    public RuntimeException originalFailure;
    private final Rect frame = new Rect();
    private final SurfaceHolder holder =
            new SurfaceHolder() {
                public void setFixedSize(int width, int height) {
                    if (rejectResize) throw new IllegalStateException("resize not allowed");
                    requestedWidth = width;
                    requestedHeight = height;
                }

                public Rect getSurfaceFrame() {
                    return frame;
                }
            };

    public SurfaceHolder getHolder() {
        return holder;
    }

    public void updateSurface() {
        ++originalCalls;
        if (originalFailure != null) throw originalFailure;
        frame.right = requestedWidth < 0 ? layoutWidth : requestedWidth;
        frame.bottom = requestedHeight < 0 ? layoutHeight : requestedHeight;
    }
}
