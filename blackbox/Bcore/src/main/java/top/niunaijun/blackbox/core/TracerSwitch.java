package top.niunaijun.blackbox.core;

import java.io.File;

import top.niunaijun.blackbox.BlackBoxCore;

/** "Trace mode: + watch/break" from Settings, read by a guest before it starts. */
public final class TracerSwitch {
    public static final String FLAG_PATH = "config/allow_rgt_tracer";

    private TracerSwitch() {
    }

    public static File flagFile(File filesDir) {
        return new File(filesDir, FLAG_PATH);
    }

    public static boolean isEnabled() {
        try {
            return flagFile(BlackBoxCore.getContext().getFilesDir()).isFile();
        } catch (Throwable ignored) {
            return false;
        }
    }
}
