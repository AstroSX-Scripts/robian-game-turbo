package com.yassernull.robiangameturbo.screen;

import java.util.Locale;

/**
 * The screen keys of a game's profile (key=value lines as the app writes them), read the way the
 * module's companion reads them: SCREEN_RESOLUTION, SCREEN_FPS, SCREEN_DPI and GAME_FPS. A missing,
 * "Default" or invalid value leaves that part as the device has it.
 */
final class ScreenSettings {
    int width, height, dpi;
    float fps;
    long frameInterval;

    static ScreenSettings parse(String profile) {
        ScreenSettings settings = new ScreenSettings();
        if (profile == null) return settings;
        for (String line : profile.split("\n")) {
            int equal = line.indexOf('=');
            if (equal <= 0) continue;
            String key = line.substring(0, equal).trim().toUpperCase(Locale.ROOT);
            String value = unquoted(line.substring(equal + 1).trim());
            switch (key) {
                case "SCREEN_RESOLUTION":
                    int x = value.indexOf('x') >= 0 ? value.indexOf('x') : value.indexOf('X');
                    int w = x > 0 ? number(value.substring(0, x), 16384) : 0;
                    int h = x > 0 ? number(value.substring(x + 1), 16384) : 0;
                    settings.width = w > 0 && h > 0 ? w : 0;
                    settings.height = w > 0 && h > 0 ? h : 0;
                    break;
                case "SCREEN_FPS":
                    settings.fps = rate(value);
                    break;
                case "SCREEN_DPI":
                    settings.dpi = number(value, 2000);
                    break;
                case "GAME_FPS":
                    int cap = number(value, 244);
                    settings.frameInterval =
                            cap >= 10 ? (long) Math.ceil(1_000_000_000.0 / cap) : 0;
                    break;
                default:
                    break;
            }
        }
        return settings;
    }

    private static String unquoted(String value) {
        if (value.length() >= 2) {
            char first = value.charAt(0), last = value.charAt(value.length() - 1);
            if ((first == '"' && last == '"') || (first == '\'' && last == '\''))
                return value.substring(1, value.length() - 1);
        }
        return value;
    }

    /** Digits only, 1 to maximum; 0 otherwise. */
    private static int number(String text, int maximum) {
        if (text.isEmpty() || text.length() > 5) return 0;
        for (int i = 0; i < text.length(); ++i)
            if (text.charAt(i) < '0' || text.charAt(i) > '9') return 0;
        int value = Integer.parseInt(text);
        return value <= maximum ? value : 0;
    }

    /** Digits with at most one dot, 1 to 1000; 0 otherwise. */
    private static float rate(String text) {
        if (text.isEmpty() || !text.matches("[0-9]*\\.?[0-9]*") || text.equals(".")) return 0;
        float value = Float.parseFloat(text);
        return Float.isFinite(value) && value >= 1 && value <= 1000 ? value : 0;
    }
}
