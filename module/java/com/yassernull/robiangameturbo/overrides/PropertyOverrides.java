package com.yassernull.robiangameturbo.overrides;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.Map;

final class PropertyOverrides {
    static void install(Map<String, String> rules) {
        try {
            Class<?> type = Class.forName("android.os.SystemProperties");
            for (Method method : type.getDeclaredMethods()) {
                Class<?>[] args = method.getParameterTypes();
                String name = method.getName();
                if (!Modifier.isStatic(method.getModifiers())
                        || args.length < 1
                        || args[0] != String.class) continue;
                if ((name.equals("get")
                                && method.getReturnType() == String.class
                                && (args.length == 1
                                        || (args.length == 2 && args[1] == String.class)))
                        || (args.length == 2
                                && ((name.equals("getInt") && args[1] == int.class)
                                        || (name.equals("getLong") && args[1] == long.class)
                                        || (name.equals("getBoolean")
                                                && args[1] == boolean.class))))
                    OverrideHooks.add(method, new Reader(method, rules));
            }
            OverrideHooks.deoptimizeGetters(type);
        } catch (ReflectiveOperationException | RuntimeException failure) {
            OverrideHooks.failed("SystemProperties", failure);
        }
        applyBuildFields(rules);
    }

    private static void applyBuildFields(Map<String, String> rules) {
        String[][] fields = {
            {"ro.product.model", "MODEL"},
            {"ro.product.manufacturer", "MANUFACTURER"},
            {"ro.product.brand", "BRAND"},
            {"ro.product.device", "DEVICE"},
            {"ro.product.name", "PRODUCT"},
            {"ro.product.board", "BOARD"},
            {"ro.hardware", "HARDWARE"},
            {"ro.bootloader", "BOOTLOADER"},
            {"ro.build.id", "ID"},
            {"ro.build.display.id", "DISPLAY"},
            {"ro.build.fingerprint", "FINGERPRINT"},
            {"ro.build.tags", "TAGS"},
            {"ro.build.type", "TYPE"},
            {"ro.build.user", "USER"},
            {"ro.build.host", "HOST"},
            {"ro.soc.model", "SOC_MODEL"},
            {"ro.soc.manufacturer", "SOC_MANUFACTURER"}
        };
        for (String[] field : fields) {
            String value = rules.get(field[0]);
            if (value == null) continue;
            try {
                Class<?> build = Class.forName("android.os.Build");
                if (OverrideHooks.setStaticString(build, field[1], value))
                    OverrideHooks.observed("PropSpoof.Build", field[1]);
                else throw new NoSuchFieldException(field[1]);
            } catch (ReflectiveOperationException | RuntimeException failure) {
                OverrideHooks.failed("Build." + field[1], failure);
            }
        }
    }

    private static final class Reader extends OverrideHooks.Callback {
        private final Map<String, String> rules;
        private final Class<?> resultType;

        Reader(Method method, Map<String, String> rules) {
            super(method);
            this.rules = rules;
            resultType = method.getReturnType();
        }

        Object read(Object[] args) throws Throwable {
            String value = rules.get(args[0]);
            if (value == null) return invokeOriginal(args);
            OverrideHooks.observed("PropSpoof.Java", (String) args[0]);
            if (resultType == String.class)
                return !value.isEmpty() ? value : args.length > 1 && args[1] != null ? args[1] : "";
            if (resultType == boolean.class) {
                switch (value) {
                    case "1":
                    case "y":
                    case "yes":
                    case "on":
                    case "true":
                        return true;
                    case "0":
                    case "n":
                    case "no":
                    case "off":
                    case "false":
                        return false;
                    default:
                        return args[1];
                }
            }
            try {
                int start = 0;
                while (start < value.length()
                        && (value.charAt(start) == ' '
                                || (value.charAt(start) >= '\t' && value.charAt(start) <= '\r')))
                    ++start;
                String number = value.substring(start);
                int radix = 10;
                if (number.startsWith("0x") || number.startsWith("0X")) {
                    radix = 16;
                    number = number.substring(2);
                    if (number.startsWith("+") || number.startsWith("-"))
                        throw new NumberFormatException();
                }
                int digit = number.startsWith("+") || number.startsWith("-") ? 1 : 0;
                for (int i = digit; i < number.length(); ++i) {
                    char c = number.charAt(i);
                    if (!((c >= '0' && c <= '9')
                            || (radix == 16 && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))))
                        throw new NumberFormatException();
                }
                if (resultType == int.class) return Integer.valueOf(number, radix);
                return Long.valueOf(number, radix);
            } catch (NumberFormatException failure) {
                return args[1];
            }
        }
    }
}
