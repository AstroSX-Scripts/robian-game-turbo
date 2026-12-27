// The in-game menu has the sections of a game's settings, in the same order and look
package com.yassernull.robiangameturbo.ui.menu

import com.yassernull.robiangameturbo.ui.activities.main.segments.GameSettingsSection
import org.junit.Assert.assertEquals
import org.junit.Test

class MenuOrderTest {
    private val menuOnly = setOf(MenuTab.OVERVIEW, MenuTab.INTERFACE, MenuTab.MORE)

    @Test
    fun sectionsMatchTheAppsGameSettings() = assertEquals(
        GameSettingsSection.entries.map { Triple(it.name, it.title, it.icon.name) },
        MenuTab.entries.filterNot(menuOnly::contains).map { Triple(it.name, it.title, it.icon.name) },
    )
}
