package com.yassernull.robiangameturbo.overrides;

import android.content.ContentResolver;
import android.provider.Settings;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.Map;

final class SettingsOverrides {
    static void install(Map<String, String>[] rules) {
        Class<?>[] types = {Settings.System.class, Settings.Global.class, Settings.Secure.class};
        String[] groups = {"system", "global", "secure"};
        for (int i = 0; i < types.length; ++i) {
            if (rules[i + 1].isEmpty()) continue;
            try {
                for (Method method : types[i].getDeclaredMethods()) {
                    Class<?>[] args = method.getParameterTypes();
                    String name = method.getName();
                    if (!Modifier.isStatic(method.getModifiers())
                            || args.length < 2
                            || args[0] != ContentResolver.class
                            || args[1] != String.class) continue;
                    String base =
                            name.endsWith("ForUser") ? name.substring(0, name.length() - 7) : name;
                    Class<?> result = method.getReturnType();
                    if ((base.equals("getString") && result == String.class)
                            || (base.equals("getInt") && result == int.class)
                            || (base.equals("getLong") && result == long.class)
                            || (base.equals("getFloat") && result == float.class))
                        OverrideHooks.add(method, new Reader(method, rules[i + 1], groups[i]));
                }
                OverrideHooks.deoptimizeGetters(types[i]);
            } catch (RuntimeException failure) {
                OverrideHooks.failed("Settings." + groups[i], failure);
            }
        }
    }

    private static final class Reader extends OverrideHooks.Callback {
        private final Map<String, String> rules;
        private final String group;
        private final Class<?> resultType;
        private final boolean hasDefault;

        Reader(Method method, Map<String, String> rules, String group) {
            super(method);
            this.rules = rules;
            this.group = group;
            resultType = method.getReturnType();
            hasDefault =
                    method.getParameterTypes().length
                            == (method.getName().endsWith("ForUser") ? 4 : 3);
        }

        Object read(Object[] args) throws Throwable {
            String value = rules.get(args[1]);
            if (value == null) return invokeOriginal(args);
            OverrideHooks.observed("SettingsSpoof." + group, (String) args[1]);
            if (resultType == String.class) return value;
            try {
                if (resultType == int.class) return Integer.valueOf(value);
                if (resultType == long.class) return Long.valueOf(value);
                return Float.valueOf(value);
            } catch (NumberFormatException failure) {
                if (hasDefault) return args[2];
                throw new Settings.SettingNotFoundException((String) args[1]);
            }
        }
    }
}
