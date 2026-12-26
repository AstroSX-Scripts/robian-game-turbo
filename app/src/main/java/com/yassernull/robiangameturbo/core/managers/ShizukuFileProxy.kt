package com.yassernull.robiangameturbo.core.managers

import android.content.ComponentName
import android.content.Context
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.os.Build
import android.os.Environment
import android.os.IBinder
import android.os.Process
import android.util.Log
import com.yassernull.robiangameturbo.services.IFileProxyUserService
import com.yassernull.robiangameturbo.services.FileProxyUserService
import rikka.shizuku.Shizuku
import rikka.shizuku.ShizukuProvider
import java.io.File
import java.io.FileOutputStream
import java.util.Properties
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

internal object ShizukuFileProxy {
    const val REQUEST_CODE = 4401
    private const val CONFIG_NAME = "external_data_proxy.conf"
    private const val TAG = "ShizukuFileProxy"
    private const val CONNECT_TIMEOUT_SECONDS = 5L
    private const val PREFERENCES = "app_prefs"
    private const val ENABLED_KEY = "shizuku_enabled"
    private const val REPATCH_KEY = "shizuku_repatch_enabled"

    private val lock = Any()
    private var appContext: Context? = null
    private var connection: ServiceConnection? = null
    private var args: Shizuku.UserServiceArgs? = null
    private var service: IFileProxyUserService? = null
    private var socketName: String? = null
    private val rootsByPackage = LinkedHashMap<String, List<String>>()

    @Volatile
    private var lastError: String? = null
    private var permissionCallback: ((Boolean) -> Unit)? = null

    fun init(context: Context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) return
        appContext = context.applicationContext
        ShizukuProvider.enableMultiProcessSupport(true)
        runCatching {
            Shizuku.addBinderDeadListener {
                synchronized(lock) {
                    clearStateLocked()
                    appContext?.let(::deleteConfig)
                }
            }
            Shizuku.addRequestPermissionResultListener { _, grantResult ->
                val granted = grantResult == PackageManager.PERMISSION_GRANTED
                if (granted) lastError = null
                val callback = synchronized(lock) {
                    val pending = permissionCallback
                    permissionCallback = null
                    pending
                }
                callback?.invoke(granted)
            }
        }.onFailure { Log.w(TAG, "Could not register Shizuku listeners", it) }
    }

    fun isAvailable(): Boolean = Build.VERSION.SDK_INT >= Build.VERSION_CODES.N &&
        runCatching { Shizuku.pingBinder() }.getOrDefault(false)

    fun hasPermission(): Boolean = runCatching {
        isAvailable() &&
            !Shizuku.isPreV11() &&
            Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED
    }.getOrDefault(false)

    fun requestPermission(onResult: ((Boolean) -> Unit)? = null) {
        if (hasPermission()) {
            onResult?.invoke(true)
            return
        }
        if (!isAvailable()) {
            lastError = "Shizuku is not running"
            onResult?.invoke(false)
            return
        }
        synchronized(lock) {
            permissionCallback = onResult
        }
        runCatching { Shizuku.requestPermission(REQUEST_CODE) }
            .onFailure {
                lastError = it.message ?: it.javaClass.simpleName
                synchronized(lock) { permissionCallback = null }
                onResult?.invoke(false)
                Log.w(TAG, "Could not request Shizuku permission", it)
            }
    }

    fun error(): String? = lastError

    /** The user's choice in Settings; on by default. */
    fun isEnabled(context: Context): Boolean = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE).getBoolean(ENABLED_KEY, true)

    fun setEnabled(context: Context, enabled: Boolean) {
        context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE)
            .edit().putBoolean(ENABLED_KEY, enabled).apply()
        if (!enabled) stop(context)
    }

    /**
     * Whether games' Android/data and Android/obb paths are repatched to the
     * real folders through Shizuku; on by default. Off keeps Shizuku for the
     * full logcat only.
     */
    fun isRepatchEnabled(context: Context): Boolean = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE).getBoolean(REPATCH_KEY, true)

    fun setRepatchEnabled(context: Context, enabled: Boolean) {
        context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE)
            .edit().putBoolean(REPATCH_KEY, enabled).apply()
        if (!enabled) stop(context)
    }

    /**
     * Stops the user service and removes its config, so guests started
     * from now on keep their Android/data folders inside the virtual space.
     */
    fun stop(context: Context) {
        val ctx = context.applicationContext
        synchronized(lock) {
            val proxy = service
            val serviceArgs = args
            val serviceConnection = connection
            clearStateLocked()
            deleteConfig(ctx)
            runCatching { proxy?.stopServer() }
            if (serviceArgs != null && serviceConnection != null) unbind(serviceArgs, serviceConnection)
        }
        lastError = null
    }

    /**
     * Starts the proxy for [packageName]. When it can't (Shizuku off, not
     * running or not allowed, or the proxy failing), it removes any config left
     * from an earlier session, so the game starts normally, without Shizuku
     * features, instead of looking for a proxy that isn't there.
     */
    fun ensureStarted(context: Context, packageName: String): Boolean {
        val ctx = context.applicationContext
        val started = tryStart(ctx, packageName)
        if (!started) {
            val reason = lastError
            stop(ctx)
            lastError = reason
        }
        return started
    }

    private fun tryStart(ctx: Context, packageName: String): Boolean {
        appContext = ctx
        if (!isEnabled(ctx)) {
            stop(ctx)
            lastError = "Shizuku is turned off in Settings"
            return false
        }
        if (!isRepatchEnabled(ctx)) {
            stop(ctx)
            lastError = "Path repatch is turned off in Settings (Shizuku is used for logcat only)"
            return false
        }
        if (!isAvailable()) {
            lastError = "Shizuku is not running"
            return false
        }
        if (!hasPermission()) {
            lastError = "Shizuku permission is not granted"
            return false
        }
        val storageRoot = storageRoot()
        val packageRoots = listOf(
            "$storageRoot/Android/data/$packageName",
            "$storageRoot/Android/obb/$packageName",
        )

        synchronized(lock) {
            val current = service
            val currentSocket = socketName
            if (current != null && currentSocket != null) {
                rootsByPackage[packageName] = packageRoots
                val allRoots = rootsByPackage.values.flatten().distinct()
                val updated = runCatching { current.updateRoots(allRoots.toTypedArray()) }.getOrDefault(-1)
                if (updated == 0) {
                    writeConfig(ctx, currentSocket, storageRoot, rootsByPackage)
                    lastError = null
                    return true
                }
                Log.w(TAG, "Existing proxy rejected roots (code $updated); restarting")
                clearStateLocked()
                deleteConfig(ctx)
            }
            return startLocked(ctx, packageName, packageRoots, storageRoot)
        }
    }

    private fun startLocked(
        context: Context,
        packageName: String,
        packageRoots: List<String>,
        storageRoot: String,
    ): Boolean {
        val token = "rgp_${Process.myPid()}_${System.nanoTime().toString(16)}"
        val serviceArgs = Shizuku.UserServiceArgs(ComponentName(context, FileProxyUserService::class.java))
            .daemon(false)
            .debuggable(false)
            .version(1)
            .processNameSuffix("fileproxy")
        val latch = CountDownLatch(1)
        val binderHolder = arrayOfNulls<IBinder>(1)
        val serviceConnection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName?, binder: IBinder?) {
                binderHolder[0] = binder
                latch.countDown()
            }

            override fun onServiceDisconnected(name: ComponentName?) {
                synchronized(lock) {
                    clearStateLocked()
                    appContext?.let(::deleteConfig)
                }
            }
        }

        val bound = runCatching { Shizuku.bindUserService(serviceArgs, serviceConnection) }
            .onFailure {
                lastError = it.message ?: it.javaClass.simpleName
                Log.w(TAG, "Could not bind Shizuku user service", it)
            }
            .isSuccess
        if (!bound) return false

        val connected = runCatching { latch.await(CONNECT_TIMEOUT_SECONDS, TimeUnit.SECONDS) }
            .getOrElse {
                if (it is InterruptedException) Thread.currentThread().interrupt()
                false
            }
        val binder = binderHolder[0]
        if (!connected || binder == null) {
            lastError = "Timed out waiting for the Shizuku file service"
            unbind(serviceArgs, serviceConnection)
            return false
        }

        val proxy = IFileProxyUserService.Stub.asInterface(binder)
        val started = runCatching {
            proxy.startServer(token, packageRoots.toTypedArray(), Process.myPid())
        }.onFailure {
            lastError = it.message ?: it.javaClass.simpleName
            Log.w(TAG, "Could not start the Shizuku file service", it)
        }.getOrDefault(-1)
        if (started != 0) {
            lastError = "File proxy failed to start (code $started)"
            runCatching { proxy.stopServer() }
            unbind(serviceArgs, serviceConnection)
            return false
        }

        connection = serviceConnection
        args = serviceArgs
        service = proxy
        socketName = token
        rootsByPackage[packageName] = packageRoots
        writeConfig(context, token, storageRoot, rootsByPackage)
        lastError = null
        return true
    }

    private fun unbind(serviceArgs: Shizuku.UserServiceArgs, serviceConnection: ServiceConnection) {
        runCatching { Shizuku.unbindUserService(serviceArgs, serviceConnection, true) }
    }

    private fun clearStateLocked() {
        connection = null
        args = null
        service = null
        socketName = null
        rootsByPackage.clear()
    }

    private fun storageRoot(): String {
        @Suppress("DEPRECATION")
        return Environment.getExternalStorageDirectory()?.absolutePath ?: "/storage/emulated/0"
    }

    private fun writeConfig(
        context: Context,
        socket: String,
        storageRoot: String,
        roots: Map<String, List<String>>,
    ) {
        val properties = Properties()
        properties.setProperty("socket", socket)
        properties.setProperty("storageRoot", storageRoot)
        properties.setProperty("pid", Process.myPid().toString())
        properties.setProperty("packages", roots.keys.joinToString(","))
        var index = 0
        for (root in roots.values.flatten().distinct()) {
            properties.setProperty("root.${index++}", root)
        }
        val target = File(context.filesDir, CONFIG_NAME)
        val temporary = File(context.filesDir, "$CONFIG_NAME.tmp")
        runCatching {
            FileOutputStream(temporary).use { properties.store(it, null) }
            if (!temporary.renameTo(target)) {
                target.delete()
                check(temporary.renameTo(target)) { "Could not replace $CONFIG_NAME" }
            }
        }.onFailure {
            temporary.delete()
            lastError = it.message ?: it.javaClass.simpleName
            Log.w(TAG, "Could not write proxy config", it)
        }
    }

    private fun deleteConfig(context: Context) {
        File(context.filesDir, CONFIG_NAME).delete()
        File(context.filesDir, "$CONFIG_NAME.tmp").delete()
    }
}
