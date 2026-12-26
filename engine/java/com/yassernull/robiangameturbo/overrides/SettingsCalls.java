package com.yassernull.robiangameturbo.overrides;

import android.os.Bundle;

import java.util.Map;

/**
 * The settings.system, settings.global and settings.secure overrides answered at the settings
 * provider, for an environment that sees the provider's calls but cannot hook Java (the virtual
 * environment). The other environments hook Settings itself (SettingsOverrides); a game reads the
 * same values either way.
 */
public final class SettingsCalls {
    private static final String[] COMMANDS = {"GET_system", "GET_global", "GET_secure"};
    private static volatile Map<String, String>[] rules;

    private SettingsCalls() {}

    /** Takes the overrides the engine encodes; an empty payload keeps every setting. */
    public static void load(byte[] payload) {
        try {
            rules = payload == null || payload.length == 0 ? null : OverrideHooks.decode(payload);
        } catch (IllegalArgumentException failure) {
            rules = null;
            OverrideHooks.failed("settings payload", failure);
        }
    }

    /**
     * The provider's answer to the call [command] for [name], as Settings reads it ("value"), or
     * null when the setting is not overridden.
     */
    public static Bundle answer(String command, String name) {
        Map<String, String>[] current = rules;
        if (current == null || name == null) return null;
        for (int i = 0; i < COMMANDS.length; ++i) {
            if (!COMMANDS[i].equals(command)) continue;
            String value = current[i + 1].get(name);
            if (value == null) return null;
            OverrideHooks.observed("SettingsSpoof." + command.substring(4), name);
            Bundle answer = new Bundle();
            answer.putString("value", value);
            return answer;
        }
        return null;
    }

    /** Finds the command and the name among a provider call's arguments; its answer or null. */
    public static Bundle answer(Object[] args) {
        if (rules == null || args == null) return null;
        for (int i = 0; i + 1 < args.length; ++i) {
            if (args[i] instanceof String && ((String) args[i]).startsWith("GET_")) {
                Object name = args[i + 1];
                return name instanceof String ? answer((String) args[i], (String) name) : null;
            }
        }
        return null;
    }
}
