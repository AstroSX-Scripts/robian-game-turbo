// MainActivity.onResume: recreate after a language or root module change, and show a crash report
package com.yassernull.robiangameturbo.ui.activities.main.events

import com.yassernull.robiangameturbo.core.managers.RootModule
import com.yassernull.robiangameturbo.core.preferences.Preferences
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.ui.activities.main.MainActivity

internal fun MainActivity.handleOnResume() {
    if (Preferences.getLanguage(this) != currentLanguage || RootModule.isPresent(this) != currentModulePresent) {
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
