package top.niunaijun.blackbox.fake.service;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.os.IBinder;
import android.os.LocaleList;
import java.lang.reflect.Method;
import black.android.os.BRServiceManager;
import top.niunaijun.blackbox.BlackBoxCore;
import top.niunaijun.blackbox.app.BActivityThread;
import top.niunaijun.blackbox.fake.hook.BinderInvocationStub;

/** Keeps guest application locales within the guest, rather than changing the host. */
public class ILocaleManagerProxy extends BinderInvocationStub {
    public ILocaleManagerProxy() {
        super(BRServiceManager.get().getService(Context.LOCALE_SERVICE));
    }

    @Override
    protected Object getWho() {
        try {
            return Class.forName("android.app.ILocaleManager$Stub")
                    .getMethod("asInterface", IBinder.class)
                    .invoke(null, BRServiceManager.get().getService(Context.LOCALE_SERVICE));
        } catch (Exception e) {
            throw new IllegalStateException("Cannot initialize virtual locale service", e);
        }
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.LOCALE_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        String guest = BActivityThread.getAppPackageName();
        if (guest != null && args != null && args.length > 0 && guest.equals(args[0])) {
            SharedPreferences prefs = BlackBoxCore.getContext().getSharedPreferences(
                    "virtual_locales_" + BActivityThread.getUserId(), Context.MODE_PRIVATE);
            if ("getApplicationLocales".equals(method.getName())) {
                return LocaleList.forLanguageTags(prefs.getString(guest, ""));
            }
            if ("setApplicationLocales".equals(method.getName())) {
                LocaleList locales = (LocaleList) args[2];
                prefs.edit().putString(guest, locales.toLanguageTags()).apply();
                Context app = BActivityThread.getApplication();
                if (app != null) {
                    Configuration config = new Configuration(app.getResources().getConfiguration());
                    config.setLocales(locales.isEmpty() ? android.content.res.Resources.getSystem()
                            .getConfiguration().getLocales() : locales);
                    app.getResources().updateConfiguration(config, app.getResources().getDisplayMetrics());
                }
                return null;
            }
        }
        return super.invoke(proxy, method, args);
    }
}
