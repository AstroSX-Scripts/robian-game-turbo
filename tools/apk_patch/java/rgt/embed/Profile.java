package rgt.embed;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Properties;

/** This game's settings, in its own private files: no permission needed, nothing shared between games. */
final class Profile {
    private static File file;

    private Profile() {}

    static void open(Context context) {
        File folder = new File(context.getFilesDir(), "rgt");
        folder.mkdirs();
        file = new File(folder, "settings.prop");
        File[] old = folder.listFiles((parent, name) -> name.contains(".fps."));
        if (old != null) for (File counter : old) if (!new File("/proc/" + counter.getName().replaceAll(".*\\.fps\\.(\\d+).*", "$1")).exists()) counter.delete();
    }

    static String path() { return file.getAbsolutePath(); }

    static Properties read() {
        Properties values = new Properties();
        if (!file.isFile()) return values;
        try (FileInputStream input = new FileInputStream(file)) {
            values.load(input);
        } catch (IOException | IllegalArgumentException error) {
            Log.w(Engine.TAG, "Cannot read the settings", error);
        }
        return values;
    }

    /** The engine re-reads the file a few times a second, so it is replaced in one step. */
    static boolean save(String key, String value) {
        Properties values = read();
        values.setProperty(key, value);
        File next = new File(file.getPath() + ".new");
        try (FileOutputStream output = new FileOutputStream(next)) {
            values.store(output, null);
        } catch (IOException error) {
            Log.e(Engine.TAG, "Cannot save " + key, error);
            return false;
        }
        return next.renameTo(file);
    }
}
