package com.yassernull.rootgameturbo

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Process
import android.os.SystemClock
import androidx.test.platform.app.InstrumentationRegistry
import com.chucny.translator.core.ZBridge
import com.yassernull.rootgameturbo.core.VirtualAppLauncher
import com.yassernull.rootgameturbo.ui.activities.MainActivity
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File
import java.util.zip.ZipInputStream

class Arm32TranslationTest {
    private external fun pointerBits(): Int

    @Test
    fun launchesInstalledArm32Guest() {
        val pkg = InstrumentationRegistry.getArguments().getString("arm32_guest_package")
        assumeTrue("Supply arm32_guest_package for an installed guest integration check", pkg != null)
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        instrumentation.startActivitySync(Intent(instrumentation.targetContext, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val started = System.currentTimeMillis()
        VirtualAppLauncher.launch(pkg!!)
        SystemClock.sleep(5000)
        val report = File(instrumentation.targetContext.filesDir, "plugins/$pkg/runtime-report.txt")
        assertTrue("Translated guest started", report.isFile)
        val contents = report.readText()
        assertTrue(contents, contents.contains("proxy-loaded:"))
        if (InstrumentationRegistry.getArguments().getString("arm32_native_activity") == "true") {
            assertTrue("NativeActivity did not reach the guest: $contents", contents.contains("native-activity:") && contents.contains(": running"))
        }
        if (Build.VERSION.SDK_INT >= 30) {
            val manager = instrumentation.targetContext.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val crashes = manager.getHistoricalProcessExitReasons(instrumentation.targetContext.packageName, 0, 32)
                .filter { it.timestamp >= started && it.processName.startsWith("${instrumentation.targetContext.packageName}:p") && (it.reason == ApplicationExitInfo.REASON_CRASH || it.reason == ApplicationExitInfo.REASON_CRASH_NATIVE) }
            assertTrue("Guest crashed after loading its JNI proxy: ${crashes.map { it.description }}", crashes.isEmpty())
        }
    }

    @Test
    fun runsArm32NativeCodeInsideThe64BitPackage() {
        assertTrue(Process.is64Bit())
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val directory = File(instrumentation.targetContext.cacheDir, "arm32-translation-probe").apply { mkdirs() }
        ZipInputStream(instrumentation.context.assets.open("arm32-probe.zip")).use { zip ->
            var entry = zip.nextEntry
            while (entry != null) {
                val file = File(directory, entry.name)
                file.parentFile?.mkdirs()
                if (file.exists()) file.setWritable(true, true)
                file.outputStream().use { zip.copyTo(it) }
                file.setReadable(true, true)
                file.setExecutable(true, true)
                file.setReadOnly()
                entry = zip.nextEntry
            }
        }
        val plugin = File(directory, "plugins/probe")
        ZBridge.setReportFile(File(directory, "report.txt").absolutePath)
        ZBridge.activatePlugin(plugin.canonicalPath, 26, javaClass.classLoader)
        System.load(File(plugin, "proxy/libbits.so").absolutePath)
        assertEquals(ZBridge.runtimeReport(), 32, pointerBits())
    }
}
