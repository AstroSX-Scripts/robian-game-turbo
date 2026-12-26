// Game settings, Play and Exit under the games on the home screen
package com.yassernull.robiangameturbo.ui.activities.main.segments

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ExitToApp
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.ui.components.pressBounce
import com.yassernull.robiangameturbo.ui.components.pressSlide
import com.yassernull.robiangameturbo.ui.components.pressTurn

internal val PLAY_SIZE = 68.dp

/**
 * Game settings, Play and Exit. With no game selected (none added yet, or the
 * carousel still moving), Play turns gray, and its color changes smoothly, and
 * Game settings opens with every game setting locked.
 */
@Composable
internal fun homeButtons(
    selected: String?,
    starting: Boolean,
    opening: Boolean,
    onPlay: (String) -> Unit,
    onGameSettings: (String?) -> Unit,
    onExit: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = MaterialTheme.colorScheme
    val ready = selected != null
    val playColor by animateColorAsState(
        if (ready) colors.primary else colors.outline.copy(alpha = .5f),
        tween(350),
        label = "playColor",
    )
    val playContent by animateColorAsState(
        if (ready) colors.onPrimary else colors.onSurface.copy(alpha = .55f),
        tween(350),
        label = "playContent",
    )
    Row(
        horizontalArrangement = Arrangement.spacedBy(20.dp),
        verticalAlignment = Alignment.CenterVertically,
        modifier = modifier,
    ) {
        val gameSettingsPress = remember { MutableInteractionSource() }
        FilledTonalIconButton(
            onClick = { onGameSettings(selected) },
            enabled = !opening,
            interactionSource = gameSettingsPress,
            modifier = Modifier.size(52.dp).pressBounce(gameSettingsPress),
        ) {
            Icon(
                Icons.Default.Settings,
                contentDescription = stringResource(R.string.home_game_settings),
                modifier = Modifier.pressTurn(gameSettingsPress),
            )
        }
        FilledIconButton(
            onClick = { selected?.let(onPlay) },
            enabled = ready && !starting && !opening,
            // The same colors when disabled, so the change to gray is animated.
            colors = IconButtonDefaults.filledIconButtonColors(
                containerColor = playColor,
                contentColor = playContent,
                disabledContainerColor = playColor,
                disabledContentColor = playContent,
            ),
            modifier = Modifier.size(PLAY_SIZE),
        ) {
            if (starting) {
                CircularProgressIndicator(Modifier.size(28.dp), color = colors.onPrimary, strokeWidth = 3.dp)
            } else {
                Icon(Icons.Default.PlayArrow, contentDescription = stringResource(R.string.home_play), modifier = Modifier.size(36.dp))
            }
        }
        val exitPress = remember { MutableInteractionSource() }
        FilledTonalIconButton(
            onClick = onExit,
            enabled = !opening,
            interactionSource = exitPress,
            modifier = Modifier.size(52.dp).pressBounce(exitPress),
        ) {
            Icon(
                Icons.AutoMirrored.Filled.ExitToApp,
                contentDescription = stringResource(R.string.home_exit),
                modifier = Modifier.pressSlide(exitPress),
            )
        }
    }
}
