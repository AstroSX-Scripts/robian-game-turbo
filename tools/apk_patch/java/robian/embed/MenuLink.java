package robian.embed;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;
import android.view.View;

import java.util.Collections;
import java.util.Set;
import java.util.WeakHashMap;

/**
 * Keeps the menu's process bound while an activity of the game is on screen, and tells it which
 * window is in front.
 */
final class MenuLink implements ServiceConnection {
    private final Context context;
    private final Set<Activity> onScreen = Collections.newSetFromMap(new WeakHashMap<>());
    private boolean bound;
    private IBinder menu, window;

    MenuLink(Context context) {
        this.context = context;
    }

    void started(Activity activity) {
        onScreen.add(activity);
        bind();
    }

    void stopped(Activity activity) {
        onScreen.remove(activity);
        if (onScreen.isEmpty()) unbind();
    }

    /** Its window has a token only once Android added it, which is after the first resume. */
    void resumed(Activity activity) {
        View root = activity.getWindow() == null ? null : activity.getWindow().getDecorView();
        if (root == null) return;
        if (root.isAttachedToWindow()) {
            inFront(root);
            return;
        }
        root.addOnAttachStateChangeListener(
                new View.OnAttachStateChangeListener() {
                    @Override
                    public void onViewAttachedToWindow(View view) {
                        view.removeOnAttachStateChangeListener(this);
                        inFront(view);
                    }

                    @Override
                    public void onViewDetachedFromWindow(View view) {}
                });
    }

    private void inFront(View root) {
        window = root.getWindowToken();
        send();
    }

    private void send() {
        if (menu == null || window == null) return;
        Parcel data = Parcel.obtain();
        try {
            data.writeStrongBinder(window);
            menu.transact(MenuService.SHOW, data, null, IBinder.FLAG_ONEWAY);
        } catch (RemoteException error) {
            Log.w(Engine.TAG, "The menu's process ended; Android starts it again", error);
        } finally {
            data.recycle();
        }
    }

    private void bind() {
        if (bound) return;
        // Bound even when this fails: Android asks for the unbinding either way.
        bound = true;
        if (!context.bindService(
                new Intent(context, MenuService.class), this, Context.BIND_AUTO_CREATE)) {
            Log.e(Engine.TAG, "The menu's service cannot be started");
            unbind();
        }
    }

    private void unbind() {
        if (!bound) return;
        bound = false;
        menu = null;
        context.unbindService(this);
    }

    @Override
    public void onServiceConnected(ComponentName name, IBinder service) {
        if (!bound) return;
        menu = service;
        send();
    }

    @Override
    public void onServiceDisconnected(ComponentName name) {
        menu = null;
    }

    @Override
    public void onBindingDied(ComponentName name) {
        unbind();
        if (!onScreen.isEmpty()) bind();
    }
}
