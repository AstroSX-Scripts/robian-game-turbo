// Patches a game's file on the phone: what it is for on one side, the file and the buttons on the other
package com.yassernull.robiangameturbo.ui.activities.patchGame

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageInstaller
import android.net.Uri
import android.os.Bundle
import android.util.Log
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.VerticalDivider
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import androidx.core.content.IntentCompat
import androidx.lifecycle.lifecycleScope
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.LocaleManager
import com.yassernull.robiangameturbo.core.patch.GameInstaller
import com.yassernull.robiangameturbo.core.patch.PatchException
import com.yassernull.robiangameturbo.core.patch.PatchJob
import com.yassernull.robiangameturbo.core.patch.PatchState
import com.yassernull.robiangameturbo.core.patch.PatchedGame
import com.yassernull.robiangameturbo.ui.components.applyStatusBarColor
import com.yassernull.robiangameturbo.ui.components.switchRow
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class PatchGameActivity : ComponentActivity() {
    /** What became of the finished game: a text, and whether it is a failure. */
    private var outcome by mutableStateOf<Pair<String, Boolean>?>(null)

    /** The step that hands the finished game on, or 0. */
    private var busy by mutableIntStateOf(0)

    // Counts the returns to this screen: a game may have been uninstalled meanwhile.
    private var visits by mutableIntStateOf(0)

    private val answers = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (val status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)) {
                PackageInstaller.STATUS_PENDING_USER_ACTION ->
                    IntentCompat.getParcelableExtra(intent, Intent.EXTRA_INTENT, Intent::class.java)?.let(::startActivity)

                PackageInstaller.STATUS_SUCCESS -> {
                    outcome = getString(R.string.patch_installed) to false
                    visits++
                }

                // The user said no.
                PackageInstaller.STATUS_FAILURE_ABORTED -> outcome = null

                else -> outcome = getString(R.string.patch_error_install, intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE) ?: status.toString()) to true
            }
        }
    }

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleManager.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Files of a game that was in work when Android ended the app.
        if (PatchJob.state == PatchState.Idle) PatchJob.reset(this)
        ContextCompat.registerReceiver(this, answers, IntentFilter(GameInstaller.ACTION), ContextCompat.RECEIVER_NOT_EXPORTED)
        setContent {
            robianGameTurboTheme {
                applyStatusBarColor(MaterialTheme.colorScheme.surface)
                val state = PatchJob.state
                var sign by rememberSaveable { mutableStateOf(true) }
                val working = state is PatchState.Working || busy != 0
                SideEffect {
                    if (working) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) else window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                }
                Surface(Modifier.fillMaxSize()) {
                    Row(Modifier.fillMaxSize().safeDrawingPadding()) {
                        about(Modifier.weight(1f))
                        VerticalDivider()
                        Column(
                            Modifier.weight(1f).fillMaxHeight().verticalScroll(rememberScrollState()).padding(20.dp),
                            verticalArrangement = Arrangement.spacedBy(10.dp),
                        ) {
                            when (state) {
                                is PatchState.Working -> progress(state.name, stringResource(state.title), state.progress) { PatchJob.reset(this@PatchGameActivity) }
                                is PatchState.Done -> finished(state.name, state.game)
                                is PatchState.Failed -> choice(sign, { sign = it }, PatchJob.message(this@PatchGameActivity, state.error))
                                PatchState.Idle -> choice(sign, { sign = it }, null)
                            }
                        }
                    }
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        visits++
    }

    override fun onDestroy() {
        unregisterReceiver(answers)
        // A finished game takes a lot of room; one still in work goes on.
        if (isFinishing && PatchJob.state !is PatchState.Working) PatchJob.reset(this)
        super.onDestroy()
    }

    @Composable
    private fun about(modifier: Modifier) {
        Column(modifier.fillMaxHeight().verticalScroll(rememberScrollState()).padding(bottom = 20.dp)) {
            Row(Modifier.padding(4.dp), verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = ::finish) { Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.action_back)) }
                Text(stringResource(R.string.patch_game), style = MaterialTheme.typography.titleLarge)
            }
            Column(Modifier.padding(horizontal = 20.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Text(stringResource(R.string.patch_about), style = MaterialTheme.typography.bodyMedium)
                Surface(color = MaterialTheme.colorScheme.errorContainer, shape = MaterialTheme.shapes.large) {
                    Column(Modifier.fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Text(stringResource(R.string.patch_warning_title), style = MaterialTheme.typography.titleMedium)
                        Text(stringResource(R.string.patch_warning), style = MaterialTheme.typography.bodyMedium)
                    }
                }
            }
        }
    }

    @Composable
    private fun ColumnScope.choice(sign: Boolean, onSign: (Boolean) -> Unit, error: String?) {
        val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { file ->
            if (file != null) {
                outcome = null
                PatchJob.start(this@PatchGameActivity, file, sign)
            }
        }
        switchRow(
            stringResource(R.string.patch_sign),
            sign,
            note = stringResource(if (sign) R.string.patch_sign_on else R.string.patch_sign_off),
            onCheckedChange = onSign,
        )
        // File apps know no type for split games.
        Button(onClick = { pick.launch(arrayOf("*/*")) }, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.patch_choose)) }
        error?.let { Text(it, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium) }
    }

    @Composable
    private fun ColumnScope.progress(name: String, step: String, share: Float?, onCancel: () -> Unit) {
        Text(name, style = MaterialTheme.typography.titleMedium)
        Text(step, style = MaterialTheme.typography.bodyMedium)
        if (share == null) LinearProgressIndicator(Modifier.fillMaxWidth()) else LinearProgressIndicator({ share }, Modifier.fillMaxWidth())
        OutlinedButton(onClick = onCancel, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.action_cancel)) }
    }

    @Composable
    private fun ColumnScope.finished(name: String, game: PatchedGame) {
        val save = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { file -> if (file != null) save(game, file) }
        val conflict = remember(game, visits) { game.key?.let { GameInstaller.conflicts(this@PatchGameActivity, game.packageName, it) } ?: false }
        Text(stringResource(R.string.patch_done), style = MaterialTheme.typography.titleMedium)
        Text("$name\n${game.packageName}", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        if (conflict) {
            Text(stringResource(R.string.patch_conflict), color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
            OutlinedButton(
                onClick = { startActivity(Intent(Intent.ACTION_DELETE, Uri.parse("package:${game.packageName}"))) },
                enabled = busy == 0,
                modifier = Modifier.fillMaxWidth(),
            ) { Text(stringResource(R.string.patch_uninstall)) }
        }
        if (game.key != null) {
            Button(onClick = { install(game) }, enabled = busy == 0 && !conflict, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.patch_install)) }
        }
        OutlinedButton(onClick = { save.launch(outputName(name)) }, enabled = busy == 0, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.patch_save)) }
        OutlinedButton(
            onClick = {
                outcome = null
                PatchJob.reset(this@PatchGameActivity)
            },
            enabled = busy == 0,
            modifier = Modifier.fillMaxWidth(),
        ) { Text(stringResource(R.string.patch_another)) }
        if (busy != 0) {
            Text(stringResource(busy), style = MaterialTheme.typography.bodyMedium)
            LinearProgressIndicator(Modifier.fillMaxWidth())
        }
        outcome?.let { (text, failed) -> Text(text, color = if (failed) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.primary) }
    }

    private fun install(game: PatchedGame) = handOn(R.string.patch_installing) { alive ->
        GameInstaller.install(this, game, alive)
        null
    }

    private fun save(game: PatchedGame, file: Uri) = handOn(R.string.patch_saving) { alive ->
        // "wt": a file that is replaced may have been longer.
        (contentResolver.openOutputStream(file, "wt") ?: throw PatchException(R.string.patch_error_write)).use { game.save(it, alive) }
        getString(R.string.patch_saved)
    }

    /** Runs [work] off the main thread; the text it gives is shown when it is done. */
    private fun handOn(title: Int, work: (alive: () -> Unit) -> String?) {
        if (busy != 0) return
        busy = title
        outcome = null
        lifecycleScope.launch {
            try {
                withContext(Dispatchers.IO) { work { ensureActive() } }?.let { outcome = it to false }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Throwable) {
                Log.e("PatchGameActivity", "The patched game cannot be handed on", error)
                outcome = PatchJob.message(this@PatchGameActivity, error) to true
            } finally {
                busy = 0
            }
        }
    }
}

/** The name of the patched copy of a file: of the same kind, as Android and installers go by it. */
internal fun outputName(name: String): String {
    val dot = name.lastIndexOf('.').takeIf { it > 0 } ?: return "${name}_turbo.apk"
    return name.substring(0, dot) + "_turbo" + name.substring(dot)
}
