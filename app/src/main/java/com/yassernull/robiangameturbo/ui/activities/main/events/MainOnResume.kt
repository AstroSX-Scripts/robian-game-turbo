// MainActivity.onResume: recreate after a language or mode change, and show a crash report
package com.yassernull.robiangameturbo.ui.activities.main.events

import com.yassernull.robiangameturbo.core.preferences.Preferences
import com.yassernull.robiangameturbo.core.virtual.VirtualMode
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.ui.activities.main.MainActivity

internal fun MainActivity.handleOnResume() {
    val virtualMode = VirtualMode.isOn(this)
    if (Preferences.getLanguage(this) != currentLanguage || virtualMode != currentVirtualMode) {
        recreate()
        return
    }
    Thread {
        repeat(4) { attempt ->
            if (attempt > 0) Thread.sleep(500)
            val report = runCatching { VirtualSessionLog.pendingCrash(applicationContext) }.getOrNull()
            if (report != null) {
                runOnUiThread { if (!isDestroyed) pendingVirtualCrash = report }
                return@Thread
            }
        }
    }.start()
}
