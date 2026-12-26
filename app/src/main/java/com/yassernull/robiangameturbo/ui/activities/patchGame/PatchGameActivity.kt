// Patches a game's file on the phone and saves the copy beside it, with a list of the games patched before
package com.yassernull.robiangameturbo.ui.activities.patchGame

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.text.format.DateFormat
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Error
import androidx.compose.material.icons.filled.FileOpen
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.LocaleManager
import com.yassernull.robiangameturbo.core.patch.PatchHistory
import com.yassernull.robiangameturbo.core.patch.PatchJob
import com.yassernull.robiangameturbo.core.patch.PatchOutput
import com.yassernull.robiangameturbo.core.patch.PatchRecord
import com.yassernull.robiangameturbo.core.patch.PatchState
import com.yassernull.robiangameturbo.core.patch.PatchTarget
import com.yassernull.robiangameturbo.ui.components.DISABLED_ALPHA
import com.yassernull.robiangameturbo.ui.components.appScreen
import com.yassernull.robiangameturbo.ui.components.applyStatusBarColor
import com.yassernull.robiangameturbo.ui.components.switchRow
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme
import java.util.Date

private val DONE_GREEN = Color(0xFF43A047)

class PatchGameActivity : ComponentActivity() {
    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleManager.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Files of a game that was in work when Android ended the app.
        if (PatchJob.state == PatchState.Idle) PatchJob.reset(this)
        PatchHistory.load(this)
        setContent {
            robianGameTurboTheme {
                applyStatusBarColor(MaterialTheme.colorScheme.surface)
                val state = PatchJob.state
                var sign by rememberSaveable { mutableStateOf(true) }
                var replaceEngine by rememberSaveable { mutableStateOf(false) }
                SideEffect {
                    if (state is PatchState.Working) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) else window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                }
                appScreen(stringResource(R.string.patch_game), onBack = ::finish, actions = { historyMenu(PatchHistory.records.orEmpty().isNotEmpty()) }) {
                    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        switchRow(stringResource(R.string.patch_sign), sign, enabled = state !is PatchState.Working) { sign = it }
                        switchRow(
                            stringResource(R.string.patch_force_replace),
                            replaceEngine,
                            enabled = state !is PatchState.Working,
                            note = stringResource(R.string.patch_force_replace_note),
                        ) { replaceEngine = it }
                        chooser(sign, replaceEngine, enabled = state !is PatchState.Working)
                        when (state) {
                            is PatchState.Working -> progress(state.name, stringResource(state.title), state.progress) { PatchJob.reset(this@PatchGameActivity) }
                            PatchState.Idle -> history(PatchHistory.records.orEmpty())
                        }
                    }
                }
            }
        }
    }

    override fun onDestroy() {
        if (isFinishing && PatchJob.state !is PatchState.Working) PatchJob.reset(this)
        super.onDestroy()
    }

    /**
     * The row that picks the game's file. The copy is saved in the same folder,
     * which Android lets this app write in only once the user allowed it: when
     * it has not, the folder picker opens on it, and the copy goes in the folder
     * chosen there. Without one, it goes in Download.
     */
    @Composable
    private fun ColumnScope.chooser(sign: Boolean, replaceEngine: Boolean, enabled: Boolean) {
        var waiting by rememberSaveable { mutableStateOf<Uri?>(null) }
        val allowFolder = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) { tree ->
            val file = waiting ?: return@rememberLauncherForActivityResult
            waiting = null
            val chosen = tree?.let {
                runCatching { contentResolver.takePersistableUriPermission(it, Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION) }
                PatchOutput.chosen(it)
            }
            val folder = PatchOutput.folderOf(this@PatchGameActivity, file)
            start(file, sign, replaceEngine, folder?.let { PatchOutput.target(this@PatchGameActivity, it) } ?: chosen ?: PatchOutput.fallback())
        }
        val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { file ->
            if (file == null) return@rememberLauncherForActivityResult
            val folder = PatchOutput.folderOf(this@PatchGameActivity, file)
            val target = folder?.let { PatchOutput.target(this@PatchGameActivity, it) }
            if (target != null) {
                start(file, sign, replaceEngine, target)
            } else {
                waiting = file
                allowFolder.launch(folder?.let(PatchOutput::folderUri))
            }
        }
        // File apps know no type for split games, so it asks for any file.
        ListItem(
            headlineContent = { Text(stringResource(R.string.patch_choose)) },
            leadingContent = { Icon(Icons.Default.FileOpen, contentDescription = null) },
            modifier = Modifier.fillMaxWidth().alpha(if (enabled) 1f else DISABLED_ALPHA).clickable(enabled = enabled) { pick.launch(arrayOf("*/*")) },
        )
    }

    private fun start(file: Uri, sign: Boolean, replaceEngine: Boolean, target: PatchTarget?) {
        if (target == null) {
            PatchHistory.add(this, PatchRecord(ok = false, name = file.lastPathSegment.orEmpty(), packageName = null, at = System.currentTimeMillis(), reason = getString(R.string.patch_error_no_folder)))
            return
        }
        PatchJob.start(this, file, sign, replaceEngine, target)
    }

    // The three dots at the end of the title bar.
    @Composable
    private fun historyMenu(hasHistory: Boolean) {
        var open by remember { mutableStateOf(false) }
        Box {
            IconButton(onClick = { open = true }) { Icon(Icons.Default.MoreVert, contentDescription = stringResource(R.string.more_options)) }
            DropdownMenu(expanded = open, onDismissRequest = { open = false }) {
                DropdownMenuItem(
                    text = { Text(stringResource(R.string.patch_clear_history)) },
                    enabled = hasHistory,
                    onClick = {
                        open = false
                        PatchHistory.clear(this@PatchGameActivity)
                    },
                )
            }
        }
    }

    @Composable
    private fun ColumnScope.progress(name: String, step: String, share: Float?, onCancel: () -> Unit) {
        Text(name, style = MaterialTheme.typography.titleMedium)
        Text(step, style = MaterialTheme.typography.bodyMedium)
        if (share == null) LinearProgressIndicator(Modifier.fillMaxWidth()) else LinearProgressIndicator({ share }, Modifier.fillMaxWidth())
        OutlinedButton(onClick = onCancel, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.action_cancel)) }
    }

    @Composable
    private fun ColumnScope.history(records: List<PatchRecord>) {
        if (records.isEmpty()) return
        Text(stringResource(R.string.patch_history), style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 8.dp))
        val dateFormat = DateFormat.getMediumDateFormat(this@PatchGameActivity)
        val timeFormat = DateFormat.getTimeFormat(this@PatchGameActivity)
        records.forEach { record ->
            val time = Date(record.at).let { "${dateFormat.format(it)} ${timeFormat.format(it)}" }
            ListItem(
                headlineContent = { Text(record.name) },
                supportingContent = {
                    Text(listOfNotNull(record.packageName, record.path, time, record.reason).joinToString("\n"))
                },
                leadingContent = {
                    if (record.ok) {
                        Icon(Icons.Default.CheckCircle, contentDescription = stringResource(R.string.patch_history_done), tint = DONE_GREEN)
                    } else {
                        Icon(Icons.Default.Error, contentDescription = stringResource(R.string.patch_history_failed), tint = MaterialTheme.colorScheme.error)
                    }
                },
            )
        }
    }
}
