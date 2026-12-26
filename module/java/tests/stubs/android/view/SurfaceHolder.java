package android.view;

import android.graphics.Rect;

public interface SurfaceHolder {
    void setFixedSize(int width, int height);

    Rect getSurfaceFrame();
}
