package com.yassernull.robiangameturbo.core.patch

import androidx.annotation.StringRes

/** Why a game cannot be patched, for the user to read. */
internal class PatchException(@param:StringRes val reason: Int, vararg val details: Any) : Exception("Patching failed: ${details.joinToString()}")
