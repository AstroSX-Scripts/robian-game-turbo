// Root commands, through the one shell libsu keeps open
package com.yassernull.robiangameturbo.core.managers

import com.topjohnwu.superuser.Shell

/** Every function blocks while root answers: call it off the main thread. */
internal object RootShell {
    /** The result of [command], or null without root. */
    fun run(command: String): Shell.Result? = try {
        // Without root libsu keeps a plain shell: it is closed, as root may be given later.
        Shell.getCachedShell()?.let { if (!it.isRoot) it.close() }
        Shell.getShell().takeIf { it.isRoot }?.newJob()?.add(command)?.to(ArrayList(), ArrayList())?.exec()
    } catch (_: Exception) {
        null
    }
}
