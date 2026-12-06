package com.yassernull.rootgameturbo.core

import android.content.ComponentName
import android.content.Context
import android.content.ServiceConnection
import android.os.IBinder
import android.os.ParcelFileDescriptor
import android.util.Log
import com.yassernull.rootgameturbo.ipc.ILogcatUserService
import com.yassernull.rootgameturbo.ipc.LogcatUserService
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
    private const val CONNECT_TIMEOUT_SECONDS = 5L

    class Capture(val input: InputStream, private val close: () -> Unit) : Closeable {
        override fun close() = close.invoke()
    }

    /** Starts logcat with [args] in Shizuku's shell process, or returns null to use the app's own. */
    fun open(context: Context, args: List<String>): Capture? {
        if (!ShizukuFileProxy.hasPermission()) return null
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
        val unbind = { runCatching { Shizuku.unbindUserService(serviceArgs, connection, true) } }
        if (runCatching { Shizuku.bindUserService(serviceArgs, connection) }
                .onFailure { Log.w(TAG, "Could not bind the Shizuku logcat service", it) }.isFailure
        ) {
            return null
        }
        val connected = runCatching { latch.await(CONNECT_TIMEOUT_SECONDS, TimeUnit.SECONDS) }.getOrDefault(false)
        val binder = binderHolder[0]
        if (!connected || binder == null) {
            Log.w(TAG, "Timed out waiting for the Shizuku logcat service")
            unbind()
            return null
        }
        val service = ILogcatUserService.Stub.asInterface(binder)
        val output = runCatching { service.start(args.toTypedArray()) }
            .onFailure { Log.w(TAG, "Shizuku logcat did not start", it) }.getOrNull()
        if (output == null) {
            unbind()
            return null
        }
        return Capture(ParcelFileDescriptor.AutoCloseInputStream(output)) {
            runCatching { service.stop() }
            unbind()
        }
    }
}
