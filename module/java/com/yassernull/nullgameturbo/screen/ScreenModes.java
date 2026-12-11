package com.yassernull.nullgameturbo.screen;

import android.view.Display;
import java.lang.reflect.Constructor;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashSet;

final class ScreenModes {
    private final ScreenProfile profile;
    private final Constructor<Display.Mode> constructor;
    private volatile Snapshot cached;

    private static final class Snapshot {
        final int sourceHash, sourceId;
        final Display.Mode[] modes;
        final Display.Mode active;
        Snapshot(int hash, int id, Display.Mode[] modes, Display.Mode active) {
            sourceHash = hash; sourceId = id; this.modes = modes; this.active = active;
        }
    }

    ScreenModes(ScreenProfile profile) throws ReflectiveOperationException {
        this.profile = profile;
        constructor = Display.Mode.class.getDeclaredConstructor(int.class, int.class, int.class, float.class);
        constructor.setAccessible(true);
    }

    private Snapshot snapshot(Object info) throws ReflectiveOperationException {
        Display.Mode[] real = (Display.Mode[]) ScreenProfile.get(info, "supportedModes");
        if (real == null || real.length == 0) return null;
        int activeId = ScreenProfile.integer(info, "modeId", real[0].getModeId());
        int hash = Arrays.hashCode(real);
        Snapshot previous = cached;
        if (previous != null && previous.sourceHash == hash && previous.sourceId == activeId) return previous;
        Display.Mode nativeMode = real[0];
        for (Display.Mode mode : real) if (mode.getModeId() == activeId) nativeMode = mode;
        ArrayList<Display.Mode> reported = new ArrayList<>();
        int nextId = 1;
        if (profile.modeRates.length > 0) {
            for (int i = 0; i < profile.modeRates.length; ++i)
                reported.add(constructor.newInstance(nextId++, profile.modeWidths[i], profile.modeHeights[i], profile.modeRates[i]));
        } else {
            reported.addAll(Arrays.asList(real));
            for (Display.Mode mode : real) nextId = Math.max(nextId, mode.getModeId() + 1);
        }
        float requestedRate = profile.fps > 0 ? profile.fps : nativeMode.getRefreshRate();
        Display.Mode active = reported.get(0);
        double best = Double.MAX_VALUE;
        for (Display.Mode mode : reported) {
            double score = Math.abs(mode.getRefreshRate() - requestedRate) * 1000000.0 +
                Math.abs(mode.getPhysicalWidth() - nativeMode.getPhysicalWidth()) +
                Math.abs(mode.getPhysicalHeight() - nativeMode.getPhysicalHeight());
            if (score < best) { best = score; active = mode; }
        }
        if (profile.fps > 0 && Math.abs(active.getRefreshRate() - profile.fps) > 0.001f) {
            active = constructor.newInstance(nextId, active.getPhysicalWidth(), active.getPhysicalHeight(), profile.fps);
            reported.add(active);
        }
        Snapshot value = new Snapshot(hash, activeId, reported.toArray(new Display.Mode[0]), active);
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
        LinkedHashSet<Float> rates = new LinkedHashSet<>();
        for (Display.Mode mode : value.modes) rates.add(mode.getRefreshRate());
        float[] array = new float[rates.size()]; int i = 0;
        for (Float rate : rates) array[i++] = rate;
        ScreenProfile.set(info, "supportedRefreshRates", array);
    }
}
