package com.yassernull.robiangameturbo.virtual

import android.content.Context

/**
 * Whether games run in the virtual environment. Without the root module there
 * is no other way to run them, so virtual mode is always on and can't be
 * turned off. When the module shows up, virtual mode turns off by itself, and
 * from then on it is the user's choice.
 */
object VirtualMode {
    private const val PREFERENCES = "null_game_turbo"
    private const val ENABLED_KEY = "virtual_mode_enabled"
    private const val MODULE_KEY = "root_module_present"

    // Where the root manager (Magisk, KernelSU or APatch) keeps the app's root module.
    private const val MODULE_DIR = "/data/adb/modules/zygisk-next-module-test"

    private fun preferences(context: Context) = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE)

    /** True when games run in the virtual environment. */
    fun isOn(context: Context): Boolean = !isModulePresent(context) || preferences(context).getBoolean(ENABLED_KEY, false)

    /** True when the root module was found the last time it was checked, so virtual mode can be turned off. */
    fun isModulePresent(context: Context): Boolean = preferences(context).getBoolean(MODULE_KEY, false)

    fun setEnabled(context: Context, enabled: Boolean) {
        preferences(context).edit().putBoolean(ENABLED_KEY, enabled).apply()
    }

    /**
     * Checks with root whether the module is installed and turned on, and saves
     * the answer. Virtual mode turns off when the module is newly found. Blocks
     * while root answers, so call it off the main thread. Returns true when
     * virtual mode changed.
     */
    fun refreshModuleState(context: Context): Boolean {
        val before = isOn(context)
        val present = try {
            ProcessBuilder("su", "-c", "test -d $MODULE_DIR && test ! -f $MODULE_DIR/disable").start().waitFor() == 0
        } catch (_: Exception) {
            false
        }
        if (present != isModulePresent(context)) {
            val editor = preferences(context).edit().putBoolean(MODULE_KEY, present)
            if (present) editor.putBoolean(ENABLED_KEY, false)
            editor.apply()
        }
        return isOn(context) != before
    }
}
