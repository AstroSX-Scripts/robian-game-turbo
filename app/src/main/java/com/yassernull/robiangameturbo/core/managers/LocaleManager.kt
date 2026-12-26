package com.yassernull.robiangameturbo.core.managers

import android.content.Context
import android.content.res.Configuration
import com.yassernull.robiangameturbo.core.preferences.Preferences
import java.util.Locale

object LocaleManager {
    fun wrap(context: Context): Context {
        val language = Preferences.getLanguage(context)
        val locale = Locale.forLanguageTag(language)
        Locale.setDefault(locale)

        val config = Configuration(context.resources.configuration)
        config.setLocale(locale)
        return context.createConfigurationContext(config)
    }
}
