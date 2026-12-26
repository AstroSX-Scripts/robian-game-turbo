package com.yassernull.robiangameturbo.screen;

import android.app.Activity;
import android.util.Log;
import android.view.Window;
import android.view.WindowManager;

final class WindowFrameRate {
    static void request(Activity activity, float rate) {
        Window window = activity.getWindow();
        if (window == null) return;
        WindowManager.LayoutParams parameters = window.getAttributes();
        if (Math.abs(parameters.preferredRefreshRate - rate) < 0.001f) return;
        parameters.preferredRefreshRate = rate;
        window.setAttributes(parameters);
        Log.i(
                ScreenProfile.TAG,
                "[ScreenFPS] window requestedHz="
                        + rate
                        + " preferredModeId="
                        + parameters.preferredDisplayModeId
                        + "; actual refresh depends on hardware and system policy");
    }
}
