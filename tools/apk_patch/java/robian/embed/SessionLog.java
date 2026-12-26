package robian.embed;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.Locale;

/**
 * The game's own log, from its start, in files/robian/logs/<start>.log: an app reads the lines of
 * its own processes with logcat, with no permission, so the game's and the menu's are there. The
 * in-game menu lists and shares these. The ten newest are kept.
 */
final class SessionLog {
    private static final int KEEP = 10;
    private static final long MOST_BYTES = 16L << 20;

    private SessionLog() {}

    static void start(Context context) {
        File folder = new File(new File(context.getFilesDir(), "robian"), "logs");
        if (!folder.isDirectory() && !folder.mkdirs()) return;
        File[] old = folder.listFiles();
        if (old != null && old.length >= KEEP) {
            Arrays.sort(old, (a, b) -> b.getName().compareTo(a.getName()));
            for (int i = KEEP - 1; i < old.length; i++) old[i].delete();
        }
        long started = System.currentTimeMillis();
        File file = new File(folder, started + ".log");
        String since = String.format(Locale.ROOT, "%d.%03d", started / 1000, started % 1000);
        Thread thread =
                new Thread(
                        () -> {
                            Process logcat = null;
                            try (OutputStream out = new FileOutputStream(file)) {
                                logcat =
                                        new ProcessBuilder(
                                                        "logcat",
                                                        "-b",
                                                        "main",
                                                        "-b",
                                                        "system",
                                                        "-b",
                                                        "crash",
                                                        "-v",
                                                        "threadtime",
                                                        "-T",
                                                        since)
                                                .redirectErrorStream(true)
                                                .start();
                                byte[] block = new byte[8192];
                                long written = 0;
                                int read;
                                try (InputStream in = logcat.getInputStream()) {
                                    // Written as it comes: a crash ends the process at any line.
                                    while (written < MOST_BYTES && (read = in.read(block)) > 0) {
                                        out.write(block, 0, read);
                                        written += read;
                                    }
                                }
                            } catch (IOException error) {
                                Log.w(Engine.TAG, "The game's log is not recorded", error);
                            } finally {
                                if (logcat != null) logcat.destroy();
                            }
                        },
                        "robian-session-log");
        thread.setDaemon(true);
        thread.start();
    }
}
