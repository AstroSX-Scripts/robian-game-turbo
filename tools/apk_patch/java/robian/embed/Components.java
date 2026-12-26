package robian.embed;

import android.app.Activity;
import android.app.AppComponentFactory;
import android.app.Application;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.ContentProvider;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.util.Log;

import java.io.IOException;

/**
 * Keeps the game's own Application out of the menu's process: games start their engine, services
 * and downloads there. Everywhere else the game's own factory, if it has one, does all the work.
 */
public final class Components extends AppComponentFactory {
    private AppComponentFactory game;

    private AppComponentFactory game(ClassLoader loader) {
        if (game == null) game = inMenu() ? new AppComponentFactory() : own(loader);
        return game;
    }

    // Some games name a factory they do not have. Android then uses its own, and so does this.
    private static AppComponentFactory own(ClassLoader loader) {
        try {
            String name = Built.read(loader).factory;
            if (!name.isEmpty())
                return (AppComponentFactory)
                        loader.loadClass(name).getDeclaredConstructor().newInstance();
        } catch (IOException
                | ReflectiveOperationException
                | LinkageError
                | ClassCastException error) {
            Log.w(
                    Engine.TAG,
                    "The game's component factory cannot be created; Android's own is used",
                    error);
        }
        return new AppComponentFactory();
    }

    private static boolean inMenu() {
        String process = Application.getProcessName();
        return process != null && process.endsWith(MenuService.PROCESS);
    }

    @Override
    public ClassLoader instantiateClassLoader(ClassLoader loader, ApplicationInfo info) {
        return game(loader).instantiateClassLoader(loader, info);
    }

    @Override
    public Application instantiateApplication(ClassLoader loader, String name)
            throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return inMenu() ? new Application() : game(loader).instantiateApplication(loader, name);
    }

    @Override
    public Activity instantiateActivity(ClassLoader loader, String name, Intent intent)
            throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateActivity(loader, name, intent);
    }

    @Override
    public Service instantiateService(ClassLoader loader, String name, Intent intent)
            throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateService(loader, name, intent);
    }

    @Override
    public BroadcastReceiver instantiateReceiver(ClassLoader loader, String name, Intent intent)
            throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateReceiver(loader, name, intent);
    }

    @Override
    public ContentProvider instantiateProvider(ClassLoader loader, String name)
            throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateProvider(loader, name);
    }
}
