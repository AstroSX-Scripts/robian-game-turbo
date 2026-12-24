package rgt.embed;

import android.app.Activity;
import android.app.AppComponentFactory;
import android.app.Application;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.ContentProvider;
import android.content.Intent;
import android.content.pm.ApplicationInfo;

/**
 * Keeps the game's own Application out of the menu's process: games start their engine, services and
 * downloads there. Everywhere else the game's own factory, if it has one, does all the work.
 */
public final class Components extends AppComponentFactory {
    private AppComponentFactory game;

    private AppComponentFactory game(ClassLoader loader) throws ClassNotFoundException, IllegalAccessException, InstantiationException {
        if (game == null) {
            String name = Built.FACTORY;
            game = name.isEmpty() || inMenu() ? new AppComponentFactory() : (AppComponentFactory) loader.loadClass(name).newInstance();
        }
        return game;
    }

    private static boolean inMenu() {
        return Application.getProcessName().endsWith(MenuService.PROCESS);
    }

    @Override
    public ClassLoader instantiateClassLoader(ClassLoader loader, ApplicationInfo info) {
        try {
            return game(loader).instantiateClassLoader(loader, info);
        } catch (ReflectiveOperationException error) {
            throw new IllegalStateException("The game's component factory cannot be created", error);
        }
    }

    @Override
    public Application instantiateApplication(ClassLoader loader, String name) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return inMenu() ? new Application() : game(loader).instantiateApplication(loader, name);
    }

    @Override
    public Activity instantiateActivity(ClassLoader loader, String name, Intent intent) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateActivity(loader, name, intent);
    }

    @Override
    public Service instantiateService(ClassLoader loader, String name, Intent intent) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateService(loader, name, intent);
    }

    @Override
    public BroadcastReceiver instantiateReceiver(ClassLoader loader, String name, Intent intent) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateReceiver(loader, name, intent);
    }

    @Override
    public ContentProvider instantiateProvider(ClassLoader loader, String name) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        return game(loader).instantiateProvider(loader, name);
    }
}
