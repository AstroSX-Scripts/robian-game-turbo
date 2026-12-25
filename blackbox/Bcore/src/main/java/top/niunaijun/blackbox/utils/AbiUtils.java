package top.niunaijun.blackbox.utils;

import java.io.File;
import java.io.IOException;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import top.niunaijun.blackbox.BlackBoxCore;

public class AbiUtils {
    private final Set<String> libraries = new HashSet<>();
    public static boolean isSupport(File... apks) {
        return new AbiUtils(apks).isCompatible(BlackBoxCore.is64Bit());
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
    public boolean isCompatible(boolean runtime64) {
        return isEmptyAib() || (runtime64 ? is64Bit() : is32Bit());
    }
    public boolean is64Bit() { return libraries.contains("arm64-v8a"); }
    public boolean is32Bit() { return libraries.contains("armeabi-v7a") || libraries.contains("armeabi"); }
    public boolean isEmptyAib() { return libraries.isEmpty(); }
}
