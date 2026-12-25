package top.niunaijun.blackbox.app;

import android.os.Build;

import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.lang.reflect.Proxy;
import java.util.HashSet;
import java.util.Set;

import top.niunaijun.blackbox.utils.Slog;

/**
 * Guest processes run under the host's ApplicationInfo, so the platform compat
 * framework enables every targetSdk-gated change for the host's targetSdk, not
 * the guest's. Apps that target an older SDK then hit checks that would never
 * fire on a real install, for example a PendingIntent without
 * FLAG_IMMUTABLE/FLAG_MUTABLE throwing on Android 12+, which makes services such
 * as Termux's TermuxService fail in onCreate().
 *
 * This wraps android.compat.Compatibility's delegate and reports the listed
 * changes as disabled when the guest's targetSdk is below the SDK they apply from.
 */
final class GuestCompatChanges {
    private static final String TAG = "GuestCompatChanges";

    /** PendingIntent.PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED, applies from targetSdk 31. */
    private static final long PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED = 160794467L;
    /** PendingIntent.BLOCK_MUTABLE_IMPLICIT_PENDING_INTENT, applies from targetSdk 34. */
    private static final long BLOCK_MUTABLE_IMPLICIT_PENDING_INTENT = 236704164L;

    private GuestCompatChanges() {
    }

    static void install(int guestTargetSdk) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            return;
        }
        Set<Long> disabled = new HashSet<>();
        if (guestTargetSdk < Build.VERSION_CODES.S) {
            disabled.add(PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED);
        }
        if (guestTargetSdk < 34) {
            disabled.add(BLOCK_MUTABLE_IMPLICIT_PENDING_INTENT);
        }
        if (disabled.isEmpty()) {
            return;
        }
        try {
            Class<?> compat = Class.forName("android.compat.Compatibility");
            Class<?> delegateType = Class.forName("android.compat.Compatibility$BehaviorChangeDelegate");
            Field field = delegateField(compat, delegateType);
            Object current = field.get(null);
            if (current != null && Proxy.isProxyClass(current.getClass())) {
                InvocationHandler existing = Proxy.getInvocationHandler(current);
                if (existing instanceof Handler) {
                    current = ((Handler) existing).original;
                }
            }
            Object proxy = Proxy.newProxyInstance(
                    delegateType.getClassLoader(),
                    new Class<?>[]{delegateType},
                    new Handler(current, disabled));
            field.set(null, proxy);
            Slog.d(TAG, "Disabled compat changes " + disabled + " for guest targetSdk " + guestTargetSdk);
        } catch (Throwable t) {
            Slog.w(TAG, "Unable to install guest compat changes: " + t);
        }
    }

    /**
     * The delegate field is sCallback in current libcore and was
     * sBehaviorChangeDelegate in some releases: find it by type, skipping the
     * final DEFAULT_CALLBACK.
     */
    private static Field delegateField(Class<?> compat, Class<?> delegateType) throws NoSuchFieldException {
        for (Field field : compat.getDeclaredFields()) {
            int modifiers = field.getModifiers();
            if (field.getType() == delegateType && Modifier.isStatic(modifiers) && !Modifier.isFinal(modifiers)) {
                field.setAccessible(true);
                return field;
            }
        }
        throw new NoSuchFieldException("No " + delegateType.getName() + " field in " + compat.getName());
    }

    private static final class Handler implements InvocationHandler {
        final Object original;
        private final Set<Long> disabled;

        Handler(Object original, Set<Long> disabled) {
            this.original = original;
            this.disabled = disabled;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            String name = method.getName();
            if ("isChangeEnabled".equals(name) && args != null && args.length == 1
                    && args[0] instanceof Long && disabled.contains(args[0])) {
                return false;
            }
            if (method.getDeclaringClass() == Object.class) {
                switch (name) {
                    case "equals":
                        return proxy == args[0];
                    case "hashCode":
                        return System.identityHashCode(proxy);
                    default:
                        return "GuestCompatChanges" + disabled;
                }
            }
            if (original != null) {
                try {
                    return method.invoke(original, args);
                } catch (InvocationTargetException e) {
                    throw e.getCause();
                }
            }
            return "isChangeEnabled".equals(name) ? Boolean.TRUE : null;
        }
    }
}
