package com.yassernull.robiangameturbo.screen;

import android.util.DisplayMetrics;

final class ScreenMetrics {
    private final ScreenProfile profile;

    ScreenMetrics(ScreenProfile profile) {
        this.profile = profile;
    }

    void apply(DisplayMetrics metrics, boolean rotated) throws IllegalAccessException {
        if (profile.reduces()) {
            int[] size = profile.size(rotated);
            metrics.widthPixels = size[0];
            metrics.heightPixels = size[1];
            ScreenProfile.set(metrics, "noncompatWidthPixels", size[0]);
            ScreenProfile.set(metrics, "noncompatHeightPixels", size[1]);
        }
        int density = profile.density();
        if (density > 0) {
            float fontScale = metrics.density > 0 ? metrics.scaledDensity / metrics.density : 1f;
            metrics.densityDpi = density;
            metrics.density = density / 160f;
            metrics.scaledDensity = metrics.density * fontScale;
            ScreenProfile.set(metrics, "noncompatDensityDpi", density);
            ScreenProfile.set(metrics, "noncompatDensity", metrics.density);
            ScreenProfile.set(metrics, "noncompatScaledDensity", metrics.scaledDensity);
        }
        float xDpi = profile.xDpi(), yDpi = profile.yDpi();
        if (xDpi > 0 && yDpi > 0) {
            metrics.xdpi = xDpi;
            metrics.ydpi = yDpi;
            ScreenProfile.set(metrics, "noncompatXdpi", xDpi);
            ScreenProfile.set(metrics, "noncompatYdpi", yDpi);
        }
    }

    DisplayMetrics copy(DisplayMetrics original, boolean rotated) throws IllegalAccessException {
        DisplayMetrics result = new DisplayMetrics();
        result.setTo(original);
        apply(result, rotated);
        return result;
    }

    Object displayInfo(Object original) throws ReflectiveOperationException {
        Object result =
                original.getClass().getConstructor(original.getClass()).newInstance(original);
        boolean rotated = profile.turned(original);
        if (profile.reduces()) {
            int[] size = profile.size(rotated);
            for (String field : new String[] {"appWidth", "logicalWidth"})
                ScreenProfile.set(result, field, size[0]);
            for (String field : new String[] {"appHeight", "logicalHeight"})
                ScreenProfile.set(result, field, size[1]);
            int small = Math.min(profile.width, profile.height),
                    large = Math.max(profile.width, profile.height);
            for (String field :
                    new String[] {"smallestNominalAppWidth", "smallestNominalAppHeight"})
                ScreenProfile.set(result, field, small);
            for (String field : new String[] {"largestNominalAppWidth", "largestNominalAppHeight"})
                ScreenProfile.set(result, field, large);
        }
        int density = profile.density();
        if (density > 0) ScreenProfile.set(result, "logicalDensityDpi", density);
        float xDpi = profile.xDpi(), yDpi = profile.yDpi();
        if (xDpi > 0 && yDpi > 0) {
            ScreenProfile.set(result, "physicalXDpi", xDpi);
            ScreenProfile.set(result, "physicalYDpi", yDpi);
        }
        return result;
    }
}
