package com.yassernull.robiangameturbo.core.managers

import android.content.Context

/**
 * The app's root module. Games start in the virtual environment either way;
 * the module is what applies a game's settings when it is started on its own
 * with a long press on Play.
 */
object RootModule {
    private const val PREFERENCES = "app_prefs"
    private const val PRESENT_KEY = "root_module_present"

    // Where the root manager (Magisk, KernelSU or APatch) keeps the app's root module.
    private const val MODULE_DIR = "/data/adb/modules/zygisk-next-module-test"

    private fun preferences(context: Context) = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE)

    /** True when the module was found installed and turned on the last time it was checked. */
    fun isPresent(context: Context): Boolean = preferences(context).getBoolean(PRESENT_KEY, false)

    /**
     * Checks with root whether the module is installed and turned on, and saves
     * the answer. Blocks while root answers, so call it off the main thread.
     * Returns true when the answer changed.
     */
    fun refresh(context: Context): Boolean {
        val present = try {
            ProcessBuilder("su", "-c", "test -d $MODULE_DIR && test ! -f $MODULE_DIR/disable").start().waitFor() == 0
        } catch (_: Exception) {
            false
        }
        if (present == isPresent(context)) return false
        preferences(context).edit().putBoolean(PRESENT_KEY, present).apply()
        return true
    }
}
