package top.niunaijun.blackbox.core;

import java.io.File;
import java.io.IOException;

import top.niunaijun.blackbox.BlackBoxCore;

/**
 * What one virtual game gets injected and records, which Logs and debug in its settings can turn on
 * and off, one at a time to find which part a crash comes from. Each game has a folder in the host's
 * files with a flag file for each part that is not as by default, so its process reads them before
 * it installs anything.
 */
public final class HookSwitch {
    public enum Part {
        /** Inline hooks in native code: IO, render, GPU, property and log hooks. */
        NATIVE_HOOKS("disable_native_hooks", true),
        /** Java natives replaced from native code (JniHook). */
        JAVA_HOOKS("disable_java_hooks", true),
        /** The game's settings: screen, frame generation, upscaler, textures and the rest. */
        GAME_SETTINGS("disable_game_settings", true),
        /** The log of each launch. */
        SESSION_LOG("enable_session_log", false),
        /** The copy of the game's log into the session log. */
        LOG_COPY("enable_log_copy", false),
        /** The capture of native crashes for the crash report. */
        CRASH_CAPTURE("disable_crash_capture", true),
        /** The tracer, which follows the game's own watch and break rules. */
        TRACER("enable_tracer", false);

        private final String flag;
        /** Without its flag file a part is as here; with it, the other way. */
        private final boolean onByDefault;

        Part(String flag, boolean onByDefault) {
            this.flag = flag;
            this.onByDefault = onByDefault;
        }
    }

    private HookSwitch() {
    }

    /** The folder of [packageName]'s flags in the host's [filesDir]. */
    public static File folder(File filesDir, String packageName) {
        return new File(filesDir, "config/switches/" + packageName);
    }

    public static boolean isOn(File filesDir, String packageName, Part part) {
        return new File(folder(filesDir, packageName), part.flag).isFile() != part.onByDefault;
    }

    public static void set(File filesDir, String packageName, Part part, boolean on) throws IOException {
        File flag = new File(folder(filesDir, packageName), part.flag);
        if (on == part.onByDefault) {
            flag.delete();
        } else {
            flag.getParentFile().mkdirs();
            flag.createNewFile();
        }
    }

    public static boolean isOff(String packageName, Part part) {
        try {
            return !isOn(BlackBoxCore.getContext().getFilesDir(), packageName, part);
        } catch (Throwable ignored) {
            return !part.onByDefault;
        }
    }
}
