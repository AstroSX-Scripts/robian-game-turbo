// The app's entry point: its state, and the events in events/
package com.yassernull.robiangameturbo.ui.activities.main

import android.content.Context
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.yassernull.robiangameturbo.core.managers.LocaleManager
import com.yassernull.robiangameturbo.core.virtual.VirtualPermissionGate
import com.yassernull.robiangameturbo.ui.activities.main.events.handleOnCreate
import com.yassernull.robiangameturbo.ui.activities.main.events.handleOnResume

class MainActivity : ComponentActivity() {
    internal lateinit var virtualPermissionGate: VirtualPermissionGate
    internal var pendingVirtualCrash by mutableStateOf<String?>(null)
    internal var currentLanguage = "en"
    internal var currentModulePresent = false

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleManager.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        handleOnCreate()
    }

    override fun onResume() {
        super.onResume()
        handleOnResume()
    }
}
