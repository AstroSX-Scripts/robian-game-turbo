package top.niunaijun.blackbox.core;

import java.io.File;

import top.niunaijun.blackbox.BlackBoxCore;

/**
 * "Disable all hooks" from Settings, kept as a flag file in the host's
 * files directory so a guest process reads it before it installs anything.
 * While it exists, guests start with no native hooks at all: no IO, render,
 * GPU, property, log or crash hooks, and none of the per-game settings.
 */
public final class HookSwitch {
    public static final String FLAG_PATH = "config/disable_all_hooks";

    private HookSwitch() {
    }

    public static File flagFile(File filesDir) {
        return new File(filesDir, FLAG_PATH);
    }

    public static boolean isDisabled() {
        try {
            return flagFile(BlackBoxCore.getContext().getFilesDir()).isFile();
        } catch (Throwable ignored) {
            return false;
        }
    }
}
