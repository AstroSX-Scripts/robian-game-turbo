// Look of the in-game menu: Material, Blur or Glass
package com.yassernull.robiangameturbo.ui.menu

import android.content.Context
import androidx.annotation.StringRes
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.ui.theme.ThemeSetting

internal enum class MenuLook(@param:StringRes val label: Int) { MATERIAL(R.string.menu_look_material), BLUR(R.string.menu_look_blur), GLASS(R.string.menu_look_glass) }

/** Saved for all games. [mode] and [primary] are Material's own; the other looks follow the app's theme. */
internal class MenuStyle(context: Context) {
    private val prefs = context.getSharedPreferences("game_menu", Context.MODE_PRIVATE)

    var look by mutableStateOf(MenuLook.entries.firstOrNull { it.name == prefs.getString("look", null) } ?: MenuLook.BLUR)
        private set
    var mode by mutableStateOf(prefs.getString("mode", null) ?: ThemeSetting.DARK)
        private set

    /** 0: the phone's own color. */
    var primary by mutableIntStateOf(prefs.getInt("primary", 0))
        private set
    var tab by mutableStateOf(MenuTab.entries.firstOrNull { it.name == prefs.getString("tab", null) } ?: MenuTab.OVERVIEW)
        private set

    fun choose(look: MenuLook) {
        this.look = look
        prefs.edit().putString("look", look.name).apply()
    }

    fun chooseMode(mode: String) {
        this.mode = mode
        prefs.edit().putString("mode", mode).apply()
    }

    fun choosePrimary(color: Int) {
        primary = color
        prefs.edit().putInt("primary", color).apply()
    }

    fun open(tab: MenuTab) {
        this.tab = tab
        prefs.edit().putString("tab", tab.name).apply()
    }
}
