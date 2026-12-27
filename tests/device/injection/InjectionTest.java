// Looks for the engine from Java: passes when nothing is found before it starts and every hook
// after
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;

public final class InjectionTest {
    /** A piece of code in memory that is not what its file holds. */
    private static final class Range {
        final long start;
        long end;

        Range(long start, long end) {
            this.start = start;
            this.end = end;
        }
    }

    private static int failures;
    private static int compared;

    static native boolean start(String settings);

    static native long[] hooked();

    public static void main(String[] arguments) throws Exception {
        String library = arguments[0], name = arguments[1], settings = arguments[2];
        for (String own : new String[] {"EGL", "GLESv2", "GLESv3", "vulkan", "log"}) {
            try {
                System.load(
                        System.getProperty("java.library.path").split(":")[0]
                                + "/lib"
                                + own
                                + ".so");
            } catch (UnsatisfiedLinkError missing) {
                // Not every phone has them all.
            }
        }
        List<Range> before = changedCode();
        expect(compared > 0, "no library could be compared with its file");
        expect(before.isEmpty(), "changed code found before the engine was there");
        expect(!engineLoaded(), "the engine's library found before it was loaded");
        System.load(library);
        expect(engineLoaded(), "the engine's library is loaded and was not found");
        expect(changedCode().isEmpty(), "changed code found though the engine has not started");

        expect(start(settings), "the engine did not start");
        long[] targets = hooked();
        List<Range> after = changedCode();
        int found = 0;
        for (long target : targets) {
            boolean seen = false;
            for (Range range : after) seen |= target < range.end && target + 16 > range.start;
            if (seen) found++;
            expect(seen, "not found: the hook at " + Long.toHexString(target));
        }
        expect(targets.length > 0, "the engine hooked nothing: there was nothing to find");
        System.out.println(
                "[ "
                        + (failures == 0 ? " OK " : "FAIL")
                        + " ] java/"
                        + name
                        + ": "
                        + found
                        + " of "
                        + targets.length
                        + " hooks found");
        System.out.flush();
        // The hooks stay in the libraries: leave without tearing them down.
        Runtime.getRuntime().halt(failures == 0 ? 0 : 1);
    }

    private static void expect(boolean good, String what) {
        if (good) return;
        failures++;
        System.out.println("  " + what);
    }

    private static List<String> maps() throws IOException {
        return Files.readAllLines(Paths.get("/proc/self/maps"), StandardCharsets.ISO_8859_1);
    }

    private static boolean engineLoaded() throws IOException {
        for (String line : maps()) if (line.contains("librender_engine.so")) return true;
        return false;
    }

    private static List<Range> changedCode() throws IOException {
        List<Range> changes = new ArrayList<>();
        compared = 0;
        try (RandomAccessFile memory = new RandomAccessFile("/proc/self/mem", "r")) {
            for (String line : maps()) {
                String[] parts = line.split("\\s+", 6);
                if (parts.length < 6 || parts[1].charAt(2) != 'x') continue;
                if (!parts[5].matches("/(system|apex|vendor)/.*\\.so")) continue;
                int dash = parts[0].indexOf('-');
                long start = Long.parseLong(parts[0].substring(0, dash), 16);
                int size = (int) (Long.parseLong(parts[0].substring(dash + 1), 16) - start);
                byte[] loaded = new byte[size], original = new byte[size];
                int inFile;
                try (RandomAccessFile file = new RandomAccessFile(parts[5], "r")) {
                    file.seek(Long.parseLong(parts[2], 16));
                    inFile = file.read(original);
                    memory.seek(start);
                    memory.readFully(loaded);
                } catch (IOException unreadable) {
                    continue;
                }
                compared++;
                Range last = null;
                for (int i = 0; i < inFile; i++) {
                    if (loaded[i] == original[i]) continue;
                    long address = start + i;
                    if (last != null && address <= last.end + 4) {
                        last.end = address + 1;
                    } else {
                        last = new Range(address, address + 1);
                        changes.add(last);
                    }
                }
            }
        }
        return changes;
    }
}
