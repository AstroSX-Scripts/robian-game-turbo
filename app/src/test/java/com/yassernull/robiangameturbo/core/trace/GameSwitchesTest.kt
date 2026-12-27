// The log, injection and tracer switches belong to one game each
package com.yassernull.robiangameturbo.core.trace

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import top.niunaijun.blackbox.core.HookSwitch

class GameSwitchesTest {
    @get:Rule
    val files = TemporaryFolder()

    private fun state(game: String) = HookSwitch.Part.entries.associateWith { HookSwitch.isOn(files.root, game, it) }

    @Test
    fun switchesOfOneGameLeaveTheOthersAlone() {
        val defaults = state("game.other")
        for (part in HookSwitch.Part.entries) HookSwitch.set(files.root, "game.one", part, !defaults.getValue(part))
        for (part in HookSwitch.Part.entries) assertNotEquals(part.name, defaults[part], state("game.one")[part])
        assertEquals(defaults, state("game.other"))
        for (part in HookSwitch.Part.entries) HookSwitch.set(files.root, "game.one", part, defaults.getValue(part))
        assertEquals(defaults, state("game.one"))
    }

    @Test
    fun rulesAreKeptForEachGame() {
        Tracer.setRules(files.root, "game.one", "break img+0x10 log")
        assertEquals("break img+0x10 log", Tracer.rules(files.root, "game.one"))
        assertEquals("", Tracer.rules(files.root, "game.other"))
    }
}
