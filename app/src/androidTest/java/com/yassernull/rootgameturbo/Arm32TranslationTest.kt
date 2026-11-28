package com.yassernull.rootgameturbo

import android.content.Intent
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
        VirtualAppLauncher.launch(pkg!!)
        SystemClock.sleep(5000)
        val report = File(instrumentation.targetContext.filesDir, "plugins/$pkg/runtime-report.txt")
        assertTrue("Translated guest started", report.isFile)
        assertTrue(report.readText(), report.readText().contains("proxy-loaded:"))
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
