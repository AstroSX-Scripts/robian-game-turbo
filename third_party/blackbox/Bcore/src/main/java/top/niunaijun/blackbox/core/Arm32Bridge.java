package top.niunaijun.blackbox.core;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.os.Build;
import android.os.Process;
import android.util.Log;
import com.chucny.translator.core.ZBridge;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;
import top.niunaijun.blackbox.BlackBoxCore;
import top.niunaijun.blackbox.utils.AbiUtils;

/** ARM32 JNI translation within the existing ARM64 virtual process. */
public final class Arm32Bridge {
    private static final String VERSION = "ba5b8fa6a1d3e3e66dd246ae70bd26b65b7d9020-assets-input5-gles1";
    private static File files() { return BlackBoxCore.getContext().getFilesDir(); }
    private static File plugin(String pkg) { return new File(new File(files(), "plugins"), pkg); }

    public static File[] apkFiles(ApplicationInfo info, File base) {
        List<File> paths = new ArrayList<>(); paths.add(base);
        if (info != null && info.splitSourceDirs != null)
            for (String path : info.splitSourceDirs) if (!path.equals(base.getPath())) paths.add(new File(path));
        return paths.toArray(new File[0]);
    }
    public static boolean canTranslate(File... apks) {
        if (Build.VERSION.SDK_INT < 31 || !Process.is64Bit()) return false;
        AbiUtils abi = new AbiUtils(apks);
        return abi.is32Bit() && !abi.is64Bit();
    }
    public static File proxyDirectory(String pkg) { return new File(plugin(pkg), "proxy"); }
    public static boolean isTranslated(String pkg) { return new File(plugin(pkg), ".ready").isFile(); }
    public static void clearTranslation(String pkg) throws IOException {
        File marker = new File(plugin(pkg), ".ready");
        if (marker.exists() && !marker.delete()) throw new IOException("Cannot reset ARM32 profile");
    }

    private static void copy(InputStream in, File out) throws IOException {
        out.getParentFile().mkdirs();
        File temporary = File.createTempFile(out.getName() + ".", ".update", out.getParentFile());
        try {
            try (FileOutputStream stream = new FileOutputStream(temporary)) {
                byte[] buffer = new byte[16384]; int count;
                while ((count = in.read(buffer)) != -1) stream.write(buffer, 0, count);
            }
            // Replace the inode: a library mapped by another guest must never
            // be truncated or rewritten underneath that running process.
            Files.move(temporary.toPath(), out.toPath(), java.nio.file.StandardCopyOption.ATOMIC_MOVE,
                    java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        } finally {
            temporary.delete();
        }
    }
    private static synchronized void installRuntime() throws IOException {
        File directory = new File(files(), "zb"), marker = new File(directory, ".runtime-version");
        if (marker.isFile() && VERSION.equals(new String(Files.readAllBytes(marker.toPath()), StandardCharsets.UTF_8))) return;
        directory.mkdirs();
        try (ZipInputStream zip = new ZipInputStream(BlackBoxCore.getContext().getAssets().open("arm32-runtime.zip"))) {
            ZipEntry entry;long written = 0;
            while ((entry = zip.getNextEntry()) != null) {
                if (entry.isDirectory()) continue;
                File output = new File(directory, entry.getName());
                if (!output.getCanonicalPath().startsWith(directory.getCanonicalPath() + File.separator)) throw new IOException("Invalid runtime path");
                copy(zip, output);written += output.length();
                if (written > 64 * 1024 * 1024) throw new IOException("Runtime exceeds its size limit");
                output.setExecutable(true, true);output.setReadOnly();
            }
        }
        Files.write(marker.toPath(), VERSION.getBytes(StandardCharsets.UTF_8));
    }
    public static void prepare(String pkg, ApplicationInfo info, File base) throws Exception {
        File[] apks = apkFiles(info, base);
        if (!canTranslate(apks)) return;
        installRuntime();
        File root = plugin(pkg), marker = new File(root, ".ready");
        if (marker.exists() && !marker.delete()) throw new IOException("Cannot update ARM32 profile");
        File raw = new File(root, "lib");raw.mkdirs();proxyDirectory(pkg).mkdirs();
        String abi = "armeabi-v7a";
        boolean v7 = false;
        for (File apk : apks) try (ZipFile zip = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) if (entries.nextElement().getName().startsWith("lib/armeabi-v7a/")) { v7 = true;break; }
        }
        if (!v7) abi = "armeabi";
        for (File apk : apks) try (ZipFile zip = new ZipFile(apk)) {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();String name = entry.getName();
                if (!name.startsWith("lib/" + abi + "/") || !name.endsWith(".so")) continue;
                String leaf = name.substring(name.lastIndexOf('/') + 1);
                File library = new File(raw, leaf);
                try (InputStream in = zip.getInputStream(entry)) { copy(in, library); }
                ZBridge.fixGuestLibrary(library.getAbsolutePath());library.setReadOnly();
                File proxy = new File(proxyDirectory(pkg), leaf);
                try (InputStream in = Files.newInputStream(new File(files(), "zb/host/libzbproxy.so").toPath())) { copy(in, proxy); }
                proxy.setReadOnly();
            }
        }
        Files.write(marker.toPath(), VERSION.getBytes(StandardCharsets.UTF_8));
        Log.i("Arm32Bridge", "Prepared ARM32 libraries for " + pkg);
    }
    private static void refreshProxies(String pkg) throws IOException {
        File marker = new File(plugin(pkg), ".ready");
        if (VERSION.equals(new String(Files.readAllBytes(marker.toPath()), StandardCharsets.UTF_8))) return;
        File[] libraries = new File(plugin(pkg), "lib").listFiles((dir, name) -> name.endsWith(".so"));
        if (libraries == null) throw new IOException("Missing ARM32 library directory for " + pkg);
        for (File library : libraries) {
            File proxy = new File(proxyDirectory(pkg), library.getName());
            try (InputStream in = Files.newInputStream(new File(files(), "zb/host/libzbproxy.so").toPath())) { copy(in, proxy); }
            proxy.setReadOnly();
        }
        Files.write(marker.toPath(), VERSION.getBytes(StandardCharsets.UTF_8));
    }
    public static void activate(String pkg, Context context) {
        if (!isTranslated(pkg)) return;
        try {
            installRuntime();
            refreshProxies(pkg);
            ClassLoader guest = context.getClassLoader();
            boolean delegated;
            try { delegated = guest.loadClass(ZBridge.class.getName()) == ZBridge.class; }
            catch (ClassNotFoundException missing) { delegated = false; }
            if (!delegated) {
                // Proxy JNI_OnLoad must resolve the host bridge, while game classes stay isolated.
                ClassLoader parent = guest.getParent();
                ClassLoader bridgeParent = new ClassLoader(parent) {
                    @Override protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
                        if (name.startsWith("com.chucny.translator.core.")) return ZBridge.class.getClassLoader().loadClass(name);
                        return super.loadClass(name, resolve);
                    }
                };
                Field field = ClassLoader.class.getDeclaredField("parent");field.setAccessible(true);field.set(guest, bridgeParent);
            }
            ZBridge.setReportFile(new File(plugin(pkg), "runtime-report.txt").getAbsolutePath());
            ZBridge.activatePlugin(plugin(pkg).getCanonicalPath(), context.getApplicationInfo().targetSdkVersion, guest);
            Log.i("Arm32Bridge", "ARM32 translation active in ARM64 process for " + pkg);
        } catch (Exception error) { throw new IllegalStateException("Cannot start ARM32 translation", error); }
    }
}
