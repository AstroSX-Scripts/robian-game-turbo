package top.niunaijun.blackbox.core;

import java.io.File;

import top.niunaijun.blackbox.BlackBoxCore;

/**
 * The parts of what a guest gets injected, which Settings > Logs and debug can
 * turn off one at a time to find which one a crash comes from. Each part that
 * is off is a flag file in the host's files directory, so a guest process reads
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
        LOG_COPY("disable_log_copy"),
        /** The capture of native crashes for the crash report. */
        CRASH_CAPTURE("disable_crash_capture");

        private final String flag;

        Part(String flag) {
            this.flag = flag;
        }
    }

    private HookSwitch() {
    }

    public static File flagFile(File filesDir, Part part) {
        return new File(filesDir, "config/" + part.flag);
    }

    public static boolean isOff(Part part) {
        try {
            return flagFile(BlackBoxCore.getContext().getFilesDir(), part).isFile();
        } catch (Throwable ignored) {
            return false;
        }
    }
}
