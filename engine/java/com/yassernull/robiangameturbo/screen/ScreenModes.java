package com.yassernull.robiangameturbo.screen;

import android.view.Display;

import java.lang.reflect.Constructor;
import java.util.Arrays;

final class ScreenModes {
    private final ScreenProfile profile;
    private final Constructor<Display.Mode> constructor;
    private volatile Snapshot cached;

    private static final class Snapshot {
        final int sourceHash, sourceId;
        final boolean reduced;
        final Display.Mode[] modes;
        final Display.Mode active;

        Snapshot(int hash, int id, boolean reduced, Display.Mode[] modes, Display.Mode active) {
            sourceHash = hash;
            sourceId = id;
            this.reduced = reduced;
            this.modes = modes;
            this.active = active;
        }
    }

    ScreenModes(ScreenProfile profile) throws ReflectiveOperationException {
        this.profile = profile;
        constructor =
                Display.Mode.class.getDeclaredConstructor(
                        int.class, int.class, int.class, float.class);
        constructor.setAccessible(true);
    }

    private Snapshot snapshot(Object info) throws ReflectiveOperationException {
        Display.Mode[] real = (Display.Mode[]) ScreenProfile.get(info, "supportedModes");
        if (real == null || real.length == 0) return null;
        int activeId = ScreenProfile.integer(info, "modeId", real[0].getModeId());
        int hash = Arrays.hashCode(real);
        boolean reduced = profile.reduces();
        Snapshot previous = cached;
        if (previous != null
                && previous.sourceHash == hash
                && previous.sourceId == activeId
                && previous.reduced == reduced) return previous;
        Display.Mode nativeMode = real[0];
        for (Display.Mode mode : real) if (mode.getModeId() == activeId) nativeMode = mode;
        // The chosen resolution and refresh rate are the only mode the game sees.
        boolean wide = nativeMode.getPhysicalWidth() >= nativeMode.getPhysicalHeight();
        boolean same = wide == (profile.width >= profile.height);
        Display.Mode active =
                constructor.newInstance(
                        nativeMode.getModeId(),
                        !reduced
                                ? nativeMode.getPhysicalWidth()
                                : same ? profile.width : profile.height,
                        !reduced
                                ? nativeMode.getPhysicalHeight()
                                : same ? profile.height : profile.width,
                        profile.fps > 0 ? profile.fps : nativeMode.getRefreshRate());
        Snapshot value = new Snapshot(hash, activeId, reduced, new Display.Mode[] {active}, active);
        cached = value;
        return value;
    }

    void apply(Object info) throws ReflectiveOperationException {
        Snapshot value = snapshot(info);
        if (value == null) return;
        ScreenProfile.set(info, "supportedModes", value.modes.clone());
        ScreenProfile.set(info, "appsSupportedModes", value.modes.clone());
        ScreenProfile.set(info, "modeId", value.active.getModeId());
        ScreenProfile.set(info, "defaultModeId", value.active.getModeId());
        ScreenProfile.set(info, "userPreferredModeId", value.active.getModeId());
        ScreenProfile.set(info, "renderFrameRate", value.active.getRefreshRate());
        ScreenProfile.set(info, "refreshRateOverride", value.active.getRefreshRate());
        ScreenProfile.set(
                info, "supportedRefreshRates", new float[] {value.active.getRefreshRate()});
    }
}
