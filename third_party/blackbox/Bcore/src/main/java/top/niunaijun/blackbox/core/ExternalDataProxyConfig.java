package top.niunaijun.blackbox.core;

import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;

import java.io.File;
import java.io.FileInputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Properties;
import java.util.Set;

public final class ExternalDataProxyConfig {
    public final String socketName;
    public final String storageRoot;
    public final int pid;
    public final Set<String> packages;
    public final List<String> roots;

    private ExternalDataProxyConfig(String socketName, String storageRoot, int pid,
                                    Set<String> packages, List<String> roots) {
        this.socketName = socketName;
        this.storageRoot = storageRoot;
        this.pid = pid;
        this.packages = packages;
        this.roots = roots;
    }

    public static ExternalDataProxyConfig read(File file) {
        if (file == null || !file.isFile()) return null;
        Properties properties = new Properties();
        try (FileInputStream input = new FileInputStream(file)) {
            properties.load(input);
        } catch (Exception ignored) {
            return null;
        }
        String socket = properties.getProperty("socket", "");
        String storage = properties.getProperty("storageRoot", "");
        if (socket.isEmpty() || storage.isEmpty()) return null;
        int pid = 0;
        try {
            pid = Integer.parseInt(properties.getProperty("pid", "0"));
        } catch (NumberFormatException ignored) {
        }
        Set<String> packages = new HashSet<>();
        for (String value : properties.getProperty("packages", "").split(",")) {
            if (!value.isEmpty()) packages.add(value);
        }
        List<String> roots = new ArrayList<>();
        for (int index = 0; index < 256; index++) {
            String root = properties.getProperty("root." + index);
            if (root == null) break;
            if (!root.isEmpty()) roots.add(root);
        }
        return new ExternalDataProxyConfig(socket, storage, pid, packages, roots);
    }

    public boolean isAlive() {
        if (pid <= 0) return false;
        if (new File("/proc/" + pid).exists()) return true;
        // /proc can hide processes (hidepid, or a hook on the path); a null
        // signal asks the kernel directly. EPERM still means the pid exists.
        try {
            Os.kill(pid, 0);
            return true;
        } catch (ErrnoException error) {
            return error.errno == OsConstants.EPERM;
        } catch (Throwable ignored) {
            return false;
        }
    }

    public boolean hasPackage(String packageName) {
        return packages.contains(packageName);
    }

    public List<String> rootsFor(String packageName) {
        List<String> result = new ArrayList<>();
        String dataSuffix = "/Android/data/" + packageName;
        String obbSuffix = "/Android/obb/" + packageName;
        for (String root : roots) {
            if (root.endsWith(dataSuffix) || root.endsWith(obbSuffix)) result.add(root);
        }
        return result;
    }
}
