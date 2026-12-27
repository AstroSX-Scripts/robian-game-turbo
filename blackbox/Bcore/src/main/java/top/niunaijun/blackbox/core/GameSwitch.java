package top.niunaijun.blackbox.core;

import java.io.File;

import top.niunaijun.blackbox.app.BActivityThread;
import top.niunaijun.blackbox.core.env.BEnvironment;

/**
 * The parts one game can turn off, or on, from its next start, as in the patched game and the Magisk
 * module: a file of the part's name in the game's own files/robian folder. In the virtual
 * environment that folder is in the game's virtual data, which the app reaches as itself.
 * HookSwitch keeps the switches that only a virtual game has, for finding which part of BlackBox
 * a crash comes from.
 */
public final class GameSwitch {
    /** The engine: screen, frame generation, upscaler, device spoofing and the rest. */
    public static final String ENGINE = "off_engine";
    /** Touch handling: the mapping into a smaller surface, the swipe multiplier, low latency. */
    public static final String TOUCHES = "off_touches";
    /** The game's own log. Off unless its file is there. */
    public static final String GAME_LOG = "on_game_log";

    private GameSwitch() {
    }

    /** The files/robian folder of [packageName] in the virtual environment. */
    public static File folder(String packageName, int userId) {
        return new File(BEnvironment.getDataFilesDir(packageName, userId), "robian");
    }

    /** Whether the game this guest process runs has the file of [part]. */
    public static boolean isSet(String part) {
        String packageName = BActivityThread.getAppPackageName();
        return packageName != null && isSet(packageName, BActivityThread.getUserId(), part);
    }

    /** Whether [packageName] has the file of [part]. */
    public static boolean isSet(String packageName, int userId, String part) {
        try {
            return new File(folder(packageName, userId), part).exists();
        } catch (Throwable ignored) {
            return false;
        }
    }
}
