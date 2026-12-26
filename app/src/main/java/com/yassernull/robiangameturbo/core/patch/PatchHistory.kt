// The games patched on this phone, newest first, kept between visits to the patch screen
package com.yassernull.robiangameturbo.core.patch

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import org.json.JSONArray
import org.json.JSONObject

/**
 * One patched game: [name] is the game's own name, or its file's while the
 * game was not read; [packageName] is null then. A saved copy has its [path]
 * on the phone's storage. A game that failed or was cancelled has [ok] false
 * and the [reason].
 */
internal data class PatchRecord(val ok: Boolean, val name: String, val packageName: String?, val at: Long, val reason: String? = null, val path: String? = null)

internal object PatchHistory {
    private const val PREFS = "patch_history"
    private const val KEY = "records"
    private const val KEEP = 50

    /** Null until [load]. */
    var records by mutableStateOf<List<PatchRecord>?>(null)
        private set

    fun load(context: Context) {
        if (records == null) records = read(context)
    }

    fun add(context: Context, record: PatchRecord) {
        val next = (listOf(record) + (records ?: read(context))).take(KEEP)
        records = next
        write(context, next)
    }

    fun clear(context: Context) {
        records = emptyList()
        write(context, emptyList())
    }

    private fun read(context: Context): List<PatchRecord> = runCatching {
        val saved = JSONArray(context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY, null) ?: "[]")
        (0 until saved.length()).map { index ->
            val one = saved.getJSONObject(index)
            PatchRecord(
                ok = one.getBoolean("ok"),
                name = one.getString("name"),
                packageName = one.optString("package").ifEmpty { null },
                at = one.getLong("at"),
                reason = one.optString("reason").ifEmpty { null },
                path = one.optString("path").ifEmpty { null },
            )
        }
    }.getOrDefault(emptyList())

    private fun write(context: Context, list: List<PatchRecord>) {
        val saved = JSONArray()
        list.forEach { record ->
            saved.put(
                JSONObject()
                    .put("ok", record.ok)
                    .put("name", record.name)
                    .put("package", record.packageName.orEmpty())
                    .put("at", record.at)
                    .put("reason", record.reason.orEmpty())
                    .put("path", record.path.orEmpty()),
            )
        }
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY, saved.toString()).apply()
    }
}
