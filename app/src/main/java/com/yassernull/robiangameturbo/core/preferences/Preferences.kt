/*
* App-wide settings kept in shared preferences: language and theme.
*/
package com.yassernull.robiangameturbo.core.preferences

import android.content.Context
import android.content.SharedPreferences

object Preferences {
    private const val PREFS_NAME = "app_prefs"

    /** "en" or "ar": the app is in English and Arabic, any other saved value reads as English. */
    fun getLanguage(context: Context): String = if (prefs(context).getString("language", "en") == "ar") "ar" else "en"

    fun saveLanguage(
        context: Context,
        language: String,
    ) {
        prefs(context).edit().putString("language", language).commit()
    }

    /** App theme: "system", "light", "dark" or "black" (see ThemeSetting). */
    fun getTheme(context: Context): String = prefs(context).getString("theme", "system") ?: "system"

    fun saveTheme(
        context: Context,
        theme: String,
    ) {
        prefs(context).edit().putString("theme", theme).apply()
    }

    private fun prefs(context: Context): SharedPreferences = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
}
