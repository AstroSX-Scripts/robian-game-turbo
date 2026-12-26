package robian.embed;

import android.content.Context;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

/**
 * This game's settings, in its own private files and laid out as the app's: the menu is the app's
 * own.
 */
final class Profile {
    private Profile() {}

    /** The settings file, which may not exist yet. */
    static String prepare(Context context) {
        File root = new File(context.getFilesDir(), "robian");
        File folder = new File(root, "config");
        folder.mkdirs();
        File file = new File(folder, context.getPackageName());
        // Where earlier versions of this tool kept them.
        File earlier = new File(root, "settings.prop");
        if (earlier.isFile() && !file.exists()) earlier.renameTo(file);
        File[] counters = folder.listFiles((parent, name) -> name.contains(".fps."));
        if (counters != null) {
            for (File counter : counters) {
                if (!new File("/proc/" + counter.getName().replaceAll(".*\\.fps\\.(\\d+).*", "$1"))
                        .exists()) counter.delete();
            }
        }
        return file.getAbsolutePath();
    }

    /** The text of the settings file at {@code path}; empty when it does not exist yet. */
    static String text(String path) {
        File file = new File(path);
        if (!file.isFile()) return "";
        try (FileInputStream input = new FileInputStream(file)) {
            byte[] bytes = new byte[(int) Math.min(file.length(), 1 << 20)];
            int read = 0;
            while (read < bytes.length) {
                int got = input.read(bytes, read, bytes.length - read);
                if (got < 0) break;
                read += got;
            }
            return new String(bytes, 0, read, StandardCharsets.UTF_8);
        } catch (IOException error) {
            return "";
        }
    }
}
