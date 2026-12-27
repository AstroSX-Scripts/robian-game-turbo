package top.niunaijun.blackbox.core;

import java.io.File;

import top.niunaijun.blackbox.BlackBoxCore;

/**
 * The parts of what a guest gets injected, which Settings > Logs and debug can
 * turn off one at a time to find which one a crash comes from. Each part that
 * is not as by default has a flag file in the host's files directory, so a guest process reads
 * it before it installs anything.
 */
public final class HookSwitch {
    public enum Part {
        /** Inline hooks in native code: IO, render, GPU, property and log hooks. */
        NATIVE_HOOKS("disable_native_hooks"),
        /** Java natives replaced from native code (JniHook). */
        JAVA_HOOKS("disable_java_hooks"),
        /** The game's settings: screen, frame generation, upscaler, textures and the rest. */
        GAME_SETTINGS("disable_game_settings"),
        /** The copy of the game's log into the session log. */
        LOG_COPY("enable_log_copy", false),
        /** The capture of native crashes for the crash report. */
        CRASH_CAPTURE("disable_crash_capture");

        private final String flag;
        /** Without its flag file a part is as here; with it, the other way. */
        public final boolean onByDefault;

        Part(String flag) {
            this(flag, true);
        }

        Part(String flag, boolean onByDefault) {
            this.flag = flag;
            this.onByDefault = onByDefault;
        }
    }

    private HookSwitch() {
    }

    public static File flagFile(File filesDir, Part part) {
        return new File(filesDir, "config/" + part.flag);
    }

    public static boolean isOff(Part part) {
        try {
            return flagFile(BlackBoxCore.getContext().getFilesDir(), part).isFile() == part.onByDefault;
        } catch (Throwable ignored) {
            return !part.onByDefault;
        }
    }
}
