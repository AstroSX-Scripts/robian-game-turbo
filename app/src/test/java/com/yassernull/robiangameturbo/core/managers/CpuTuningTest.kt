package com.yassernull.robiangameturbo.core.managers

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class CpuTuningTest {
    @Test
    fun nothingAskedMeansNoCommand() {
        assertTrue(CpuTuning.commands(emptyMap()).isEmpty())
        assertTrue(CpuTuning.commands(mapOf("CPU_GOVERNOR" to "Default", "CPU_MIN_FREQUENCY" to "Default", "PERFORMANCE_MODE" to "false")).isEmpty())
        assertTrue(CpuTuning.commands(mapOf("CPU_GOVERNOR" to "x; reboot")).isEmpty())
    }

    @Test
    fun performanceModeWinsOverTheGovernor() {
        val commands = CpuTuning.commands(mapOf("CPU_GOVERNOR" to "walt", "PERFORMANCE_MODE" to "true"))
        assertEquals(1, commands.size)
        assertTrue("echo performance >" in commands[0])
        assertTrue("echo 2270000 >" in CpuTuning.commands(mapOf("CPU_MAX_FREQUENCY" to "2.27 GHz"))[0])
    }

    @Test
    fun aKilledAppsSettingsComeBackToo() {
        val command = CpuTuning.watching(42, "app.name", "0 walt 364800 2265600", "/data/saved.xml")
        assertTrue("while grep -q app.name /proc/42/cmdline; do sleep 2; done; echo 2265600 >" in command)
        assertTrue(command.endsWith("& echo \$!"))
        // One quoted script: a quote inside would end it early.
        assertEquals(2, command.count { it == '\'' })
    }

    @Test
    fun thePhonesOwnSettingsComeBack() {
        val commands = CpuTuning.restoring("0 walt 364800 2265600\nbroken line\n7 uag 480000 3302400\n")
        assertEquals(2, commands.size)
        assertTrue("echo uag > /sys/devices/system/cpu/cpufreq/policy7/scaling_governor" in commands[1])
        assertTrue("echo 2265600 > /sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq" in commands[0])
    }
}
