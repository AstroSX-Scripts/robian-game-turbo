package top.niunaijun.blackbox.utils;

import android.os.Build;
import java.io.File;
import java.io.IOException;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

public class AbiUtils {
    private final Set<String> libraries = new HashSet<>();
    public static boolean isSupport(File... apks) {
        return new AbiUtils(apks).isCompatible(Build.CPU_ABI);
    }
    public AbiUtils(File... apks) {
        for (File apk : apks) {
            try (ZipFile zip = new ZipFile(apk)) {
                Enumeration<? extends ZipEntry> entries = zip.entries();
                while (entries.hasMoreElements()) {
                    String name = entries.nextElement().getName();
                    if (!name.startsWith("lib/") || !name.endsWith(".so")) continue;
                    String[] parts = name.split("/");
                    if (parts.length == 3) libraries.add(parts[1]);
                }
            } catch (IOException error) {
                throw new IllegalArgumentException("Could not inspect APK ABI: " + apk, error);
            }
        }
    }
    /** Whether a process of this architecture can load the game's libraries. */
    public boolean isCompatible(String abi) {
        return isEmptyAib() || ("armeabi-v7a".equals(abi) ? is32Bit() : libraries.contains(abi));
    }
    public boolean is64Bit() { return libraries.contains("arm64-v8a"); }
    public boolean is32Bit() { return libraries.contains("armeabi-v7a") || libraries.contains("armeabi"); }
    public boolean isEmptyAib() { return libraries.isEmpty(); }
}
