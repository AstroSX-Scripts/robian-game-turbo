package com.yassernull.robiangameturbo.screen;

import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.WeakHashMap;

final class UiFrameLimiter {
    private final Field lockField, scheduledField, receiverField;
    private final Method scheduleVsync;
    private final WeakHashMap<Object, State> states = new WeakHashMap<>();

    private static final class State {
        long next, lastFrame, start, accepted, skipped, reportAccepted, reportSkipped;
        boolean failed, observed;
    }

    UiFrameLimiter(Class<?> type) throws ReflectiveOperationException {
        lockField = required(type, "mLock");
        scheduledField = required(type, "mFrameScheduled");
        receiverField = required(type, "mDisplayEventReceiver");
        scheduleVsync = type.getDeclaredMethod("scheduleVsyncLocked");
        scheduleVsync.setAccessible(true);
    }

    private static Field required(Class<?> type, String name) throws NoSuchFieldException {
        Field field = type.getDeclaredField(name);
        field.setAccessible(true);
        return field;
    }

    boolean defer(Object choreographer, long frameTime) {
        // The cap can change, or go, while the game runs.
        final long interval = ScreenHooks.frameInterval();
        if (interval <= 0) return false;
        final long tolerance = Math.min(500000L, interval / 20);
        State state;
        synchronized (states) {
            state = states.get(choreographer);
            if (state == null) {
                state = new State();
                states.put(choreographer, state);
            }
        }
        if (state.failed || frameTime <= 0) return false;
        try {
            Object lock = lockField.get(choreographer);
            if (lock == null) throw new IllegalStateException("missing frame scheduling lock");
            synchronized (lock) {
                if (!scheduledField.getBoolean(choreographer)) return false;
                if (receiverField.get(choreographer) == null)
                    throw new IllegalStateException("VSYNC receiver unavailable");
                if (state.next > 0
                        && frameTime > state.lastFrame
                        && frameTime + tolerance < state.next) {
                    scheduleVsync.invoke(choreographer);
                    ++state.skipped;
                    report(state, interval);
                    return true;
                }
                if (state.next == 0
                        || frameTime <= state.lastFrame
                        || frameTime - state.next > interval) state.next = frameTime + interval;
                else state.next += interval;
                state.lastFrame = frameTime;
                ++state.accepted;
                if (!state.observed) {
                    state.observed = true;
                    Log.i(
                            ScreenProfile.TAG,
                            "[FrameLimitUI] callback pacing active cap="
                                    + (1e9 / interval)
                                    + "/s thread="
                                    + Thread.currentThread().getName());
                }
                report(state, interval);
                return false;
            }
        } catch (ReflectiveOperationException | RuntimeException failure) {
            state.failed = true;
            ScreenProfile.failed("UI frame cap unavailable for this Choreographer", failure);
            return false;
        }
    }

    private void report(State state, long interval) {
        long now = System.nanoTime();
        if (state.start == 0) {
            state.start = now;
            return;
        }
        long elapsed = now - state.start;
        if (elapsed < 4000000000L) return;
        Log.i(
                ScreenProfile.TAG,
                "[FrameLimitUI] acceptedCallbacks="
                        + state.accepted
                        + " skippedVsync="
                        + state.skipped
                        + " dispatchRate="
                        + ((state.accepted - state.reportAccepted) * 1e9 / elapsed)
                        + "/s skippedInterval="
                        + (state.skipped - state.reportSkipped)
                        + " target="
                        + (1e9 / interval)
                        + "/s (not displayed FPS)");
        state.start = now;
        state.reportAccepted = state.accepted;
        state.reportSkipped = state.skipped;
    }
}
