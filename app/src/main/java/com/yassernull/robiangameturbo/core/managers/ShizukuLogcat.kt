package com.yassernull.robiangameturbo.core.managers

import android.content.ComponentName
import android.content.Context
import android.content.ServiceConnection
import android.os.IBinder
import android.os.ParcelFileDescriptor
import android.util.Log
import com.yassernull.robiangameturbo.services.ILogcatUserService
import com.yassernull.robiangameturbo.services.LogcatUserService
import rikka.shizuku.Shizuku
import java.io.Closeable
import java.io.InputStream
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * logcat through Shizuku, when the user granted it: as the shell user it
 * captures every process's log, not only this app's. Call off the main thread.
 */
internal object ShizukuLogcat {
    private const val TAG = "ShizukuLogcat"
    private const val CONNECT_TIMEOUT_SECONDS = 10L

    class Capture(val input: InputStream, private val close: () -> Unit) : Closeable {
        override fun close() = close.invoke()
    }

    /** Why the last [open] returned null, for the session log. */
    @Volatile var lastFailure: String = ""
        private set

    /** Starts logcat with [args] in Shizuku's shell process, or returns null to use the app's own. */
    fun open(context: Context, args: List<String>): Capture? {
        lastFailure = ""
        if (!ShizukuFileProxy.isEnabled(context)) {
            lastFailure = "Shizuku is turned off in Settings"
            return null
        }
        if (!ShizukuFileProxy.hasPermission()) {
            lastFailure = "Shizuku is not running or not granted"
            return null
        }
        val serviceArgs = Shizuku.UserServiceArgs(ComponentName(context.applicationContext, LogcatUserService::class.java))
            .daemon(false)
            .debuggable(false)
            .version(1)
            .processNameSuffix("logcat")
        val latch = CountDownLatch(1)
        val binderHolder = arrayOfNulls<IBinder>(1)
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName?, binder: IBinder?) {
                binderHolder[0] = binder
                latch.countDown()
            }

            override fun onServiceDisconnected(name: ComponentName?) = Unit
        }
        // The service stays alive between sessions: a new session starts right after the last one
        // closes, and removing the service then raced the next bind, which timed out.
        val unbind = { runCatching { Shizuku.unbindUserService(serviceArgs, connection, false) } }
        if (runCatching { Shizuku.bindUserService(serviceArgs, connection) }
                .onFailure { Log.w(TAG, "Could not bind the Shizuku logcat service", it) }.isFailure
        ) {
            lastFailure = "the Shizuku service could not be bound"
            return null
        }
        val connected = runCatching { latch.await(CONNECT_TIMEOUT_SECONDS, TimeUnit.SECONDS) }.getOrDefault(false)
        val binder = binderHolder[0]
        if (!connected || binder == null) {
            Log.w(TAG, "Timed out waiting for the Shizuku logcat service")
            lastFailure = "the Shizuku service did not connect in ${CONNECT_TIMEOUT_SECONDS}s"
            unbind()
            return null
        }
        val service = ILogcatUserService.Stub.asInterface(binder)
        val output = runCatching { service.start(args.toTypedArray()) }
            .onFailure { Log.w(TAG, "Shizuku logcat did not start", it) }.getOrNull()
        if (output == null) {
            lastFailure = "logcat did not start in Shizuku"
            unbind()
            return null
        }
        return Capture(ParcelFileDescriptor.AutoCloseInputStream(output)) {
            runCatching { service.stop() }
            unbind()
        }
    }
}
