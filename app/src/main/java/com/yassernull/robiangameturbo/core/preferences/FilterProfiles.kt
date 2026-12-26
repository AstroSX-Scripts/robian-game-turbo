package com.yassernull.robiangameturbo.core.preferences

import java.net.URLDecoder
import java.net.URLEncoder

/**
 * A named set of filters: the FILTER_* settings it changes from their
 * defaults. An empty [name] is the first profile's, shown in the user's
 * language.
 */
internal data class FilterProfile(val name: String, val values: Map<String, String> = emptyMap()) {
    /** This profile with [changes] made; a value that is null or the default is dropped. */
    fun with(changes: Map<String, String?>): FilterProfile {
        val next = values.toMutableMap()
        changes.forEach { (key, value) -> if (value == null || value == FilterProfiles.DEFAULTS[key]) next.remove(key) else next[key] = value }
        return copy(values = next)
    }

    fun value(key: String): String = values[key] ?: FilterProfiles.DEFAULTS.getValue(key)
}

/**
 * A game's filter profiles, kept in its settings. The active profile's values
 * are also written as the FILTER_* settings themselves, which the engine reads.
 */
internal object FilterProfiles {
    const val LIST_KEY = "FILTER_PROFILES"
    const val ACTIVE_KEY = "FILTER_PROFILE"

    /** Every setting a profile holds, with the value that changes nothing. */
    val DEFAULTS: Map<String, String> = mapOf(
        "FILTER_RED" to "255", "FILTER_GREEN" to "255", "FILTER_BLUE" to "255",
        "FILTER_SATURATION" to "100",
        "FILTER_EXPOSURE" to "0", "FILTER_CONTRAST" to "0", "FILTER_VIBRANCE" to "0",
        "FILTER_TEMPERATURE" to "0", "FILTER_TINT" to "0",
        "FILTER_SHADOWS" to "0", "FILTER_HIGHLIGHTS" to "0",
        "FILTER_HUE" to "0",
        "FILTER_HSL" to List(18) { "0" }.joinToString(","),
    )

    /** The profiles in [values], or one default profile with the filters set now. */
    fun read(values: Map<String, String>): List<FilterProfile> {
        val list = values[LIST_KEY].orEmpty()
        val stored = if (list.isEmpty()) emptyList() else list.split(',').map(::decode)
        return stored.ifEmpty { listOf(FilterProfile("").with(DEFAULTS.keys.associateWith { values[it] })) }
    }

    fun active(values: Map<String, String>, count: Int): Int = values[ACTIVE_KEY]?.toIntOrNull()?.takeIf { it in 0 until count } ?: 0

    /** The settings that keep [profiles] and apply the one at [active]. */
    fun changes(profiles: List<FilterProfile>, active: Int): Map<String, String?> =
        mapOf(LIST_KEY to profiles.joinToString(",", transform = ::encode), ACTIVE_KEY to active.toString()) +
            DEFAULTS.keys.associateWith { profiles[active].values[it] }

    // name&KEY=value&KEY=value, each part URL-encoded, so no , & or = is left in it.
    private fun encode(profile: FilterProfile): String =
        (listOf(profile.name) + profile.values.map { (key, value) -> "$key=$value" }).joinToString("&") { URLEncoder.encode(it, "UTF-8") }

    private fun decode(text: String): FilterProfile {
        val parts = text.split('&')
        val values = parts.drop(1).mapNotNull { part ->
            val pair = URLDecoder.decode(part, "UTF-8").split('=', limit = 2)
            if (pair.size == 2 && pair[0] in DEFAULTS) pair[0] to pair[1] else null
        }.toMap()
        return FilterProfile(URLDecoder.decode(parts.first(), "UTF-8"), values)
    }
}
