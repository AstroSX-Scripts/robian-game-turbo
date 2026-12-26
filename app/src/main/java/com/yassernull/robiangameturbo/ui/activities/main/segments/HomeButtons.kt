// Game settings, Play and Exit under the games on the home screen
package com.yassernull.robiangameturbo.ui.activities.main.segments

import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ExitToApp
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.ui.components.glassButton
import com.yassernull.robiangameturbo.ui.components.pressBounce
import com.yassernull.robiangameturbo.ui.components.pressSlide

internal val PLAY_SIZE = 68.dp
private val SIDE_SIZE = 52.dp

/**
 * Game settings, Play and Exit, as clear circles over the background. Play
 * starts the game in the virtual environment; a long press starts it on its
 * own, outside it. With no
 * game selected (none added yet, or the carousel still moving), Play fades, and
 * Game settings opens with every game setting locked.
 */
@Composable
internal fun homeButtons(
    selected: String?,
    starting: Boolean,
    opening: Boolean,
    onPlay: (String) -> Unit,
    onPlayOnItsOwn: (String) -> Unit,
    onGameSettings: (String?) -> Unit,
    onExit: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val ready = selected != null
    Row(
        horizontalArrangement = Arrangement.spacedBy(20.dp),
        verticalAlignment = Alignment.CenterVertically,
        modifier = modifier,
    ) {
        val gameSettingsPress = remember { MutableInteractionSource() }
        glassButton(
            onClick = { onGameSettings(selected) },
            enabled = !opening,
            size = SIDE_SIZE,
            interactionSource = gameSettingsPress,
            modifier = Modifier.pressBounce(gameSettingsPress),
        ) {
            Icon(Icons.Default.Tune, contentDescription = stringResource(R.string.home_game_settings))
        }
        glassButton(
            onClick = { selected?.let(onPlay) },
            enabled = ready && !starting && !opening,
            size = PLAY_SIZE,
            onLongClick = { selected?.let(onPlayOnItsOwn) },
        ) {
            if (starting) {
                CircularProgressIndicator(Modifier.size(28.dp), color = LocalContentColor.current, strokeWidth = 3.dp)
            } else {
                Icon(Icons.Default.PlayArrow, contentDescription = stringResource(R.string.home_play), modifier = Modifier.size(36.dp))
            }
        }
        val exitPress = remember { MutableInteractionSource() }
        glassButton(
            onClick = onExit,
            enabled = !opening,
            size = SIDE_SIZE,
            interactionSource = exitPress,
            modifier = Modifier.pressBounce(exitPress),
        ) {
            Icon(
                Icons.AutoMirrored.Filled.ExitToApp,
                contentDescription = stringResource(R.string.home_exit),
                modifier = Modifier.pressSlide(exitPress),
            )
        }
    }
}
