package com.yassernull.nullgameturbo.ui.home

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.spring
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.Image
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.PageSize
import androidx.compose.foundation.pager.PagerDefaults
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ExitToApp
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.yassernull.nullgameturbo.R
import kotlinx.coroutines.launch
import kotlin.math.absoluteValue

data class HomeGame(val packageName: String, val label: String, val icon: ImageBitmap)

// Pages in the looping carousel. The pager starts in the middle, so in practice
// the user can swipe forever in both directions.
private const val LOOP_PAGES = 100_000

// With fewer games than this, each game shows once and the carousel stops at the ends.
private const val MIN_GAMES_TO_LOOP = 3
private val TILE_SIZE = 128.dp

/**
 * Home screen: a moving background, the selected games in a horizontal
 * carousel where the centered game is large and the others shrink and fade with
 * distance, and under it Play, Game settings and Exit. The app's own settings
 * button sits at the bottom.
 */
@Composable
fun gameHome(
    games: List<HomeGame>,
    activePackage: String?,
    starting: Boolean,
    error: String?,
    onActiveChange: (String) -> Unit,
    onPlay: (String) -> Unit,
    onGameSettings: (String) -> Unit,
    onAddGames: () -> Unit,
    onExit: () -> Unit,
    onAppSettings: () -> Unit,
) {
    val colors = MaterialTheme.colorScheme
    var scroll by remember { mutableFloatStateOf(0f) }
    Box(Modifier.fillMaxSize()) {
        animatedBackground(scroll = { scroll })
        Column(
            Modifier.fillMaxSize().safeDrawingPadding().padding(vertical = 16.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(
                    stringResource(R.string.app_name),
                    style = MaterialTheme.typography.titleLarge,
                    color = colors.onBackground,
                    modifier = Modifier.weight(1f),
                )
                IconButton(onClick = onAddGames) {
                    Icon(Icons.Default.Add, contentDescription = stringResource(R.string.add_apps), tint = colors.onBackground)
                }
            }
            Spacer(Modifier.weight(1f))
            if (games.isEmpty()) {
                emptyHome(onAddGames)
            } else {
                gameCarousel(games, activePackage, starting, error, { scroll = it }, onActiveChange, onPlay, onGameSettings, onExit)
            }
            Spacer(Modifier.weight(1f))
            FilledTonalIconButton(onClick = onAppSettings, modifier = Modifier.size(52.dp)) {
                Icon(Icons.Default.Settings, contentDescription = stringResource(R.string.menu_settings))
            }
        }
    }
}

@Composable
private fun emptyHome(onAddGames: () -> Unit) {
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Surface(
            onClick = onAddGames,
            shape = RoundedCornerShape(32.dp),
            color = MaterialTheme.colorScheme.surface.copy(alpha = .6f),
            shadowElevation = 8.dp,
            modifier = Modifier.size(TILE_SIZE),
        ) {
            Box(contentAlignment = Alignment.Center) {
                Icon(Icons.Default.Add, contentDescription = stringResource(R.string.add_apps), modifier = Modifier.size(48.dp))
            }
        }
        Text(
            stringResource(R.string.home_empty),
            style = MaterialTheme.typography.bodyLarge,
            color = MaterialTheme.colorScheme.onBackground,
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(24.dp),
        )
    }
}

@Composable
private fun gameCarousel(
    games: List<HomeGame>,
    activePackage: String?,
    starting: Boolean,
    error: String?,
    onScroll: (Float) -> Unit,
    onActiveChange: (String) -> Unit,
    onPlay: (String) -> Unit,
    onGameSettings: (String) -> Unit,
    onExit: () -> Unit,
) {
    val colors = MaterialTheme.colorScheme
    val loop = games.size >= MIN_GAMES_TO_LOOP
    val pageCount = if (loop) LOOP_PAGES else games.size
    val startIndex = games.indexOfFirst { it.packageName == activePackage }.coerceAtLeast(0)
    val firstPage = if (loop) LOOP_PAGES / 2 - (LOOP_PAGES / 2) % games.size + startIndex else startIndex
    // A new list of games starts a new carousel, so pages keep matching games.
    val pagerState = key(games.map { it.packageName }) { rememberPagerState(initialPage = firstPage) { pageCount } }
    val scope = rememberCoroutineScope()
    val centered = games[pagerState.currentPage % games.size]

    LaunchedEffect(pagerState) {
        snapshotFlow { pagerState.currentPage + pagerState.currentPageOffsetFraction }.collect(onScroll)
    }
    // How far the carousel is between two games: 0 when settled, 1 halfway.
    val swipe = (pagerState.currentPageOffsetFraction.absoluteValue * 2f).coerceAtMost(1f)

    LaunchedEffect(pagerState, games) {
        snapshotFlow { pagerState.settledPage }.collect { page ->
            onActiveChange(games[page % games.size].packageName)
        }
    }

    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val side = ((maxWidth - TILE_SIZE) / 2).coerceAtLeast(0.dp)
        HorizontalPager(
            state = pagerState,
            pageSize = PageSize.Fixed(TILE_SIZE),
            contentPadding = PaddingValues(horizontal = side),
            beyondViewportPageCount = 2,
            // A soft spring when a swipe settles on a game.
            flingBehavior = PagerDefaults.flingBehavior(
                state = pagerState,
                snapAnimationSpec = spring(dampingRatio = Spring.DampingRatioLowBouncy, stiffness = Spring.StiffnessMediumLow),
            ),
            modifier = Modifier.fillMaxWidth().height(TILE_SIZE + 32.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) { page ->
            val game = games[page % games.size]
            Box(
                Modifier.size(TILE_SIZE).graphicsLayer {
                    // Position of this page from the center, in pages; negative is before it.
                    val offset = page - pagerState.currentPage - pagerState.currentPageOffsetFraction
                    val near = 1f - (offset.absoluteValue.coerceAtMost(2f) / 2f)
                    val scale = .55f + .45f * near
                    scaleX = scale
                    scaleY = scale
                    alpha = .3f + .7f * near
                    rotationY = (offset * -22f).coerceIn(-40f, 40f)
                    cameraDistance = 14f * density
                },
                contentAlignment = Alignment.Center,
            ) {
                Surface(
                    shape = RoundedCornerShape(30.dp),
                    color = colors.surface.copy(alpha = .55f),
                    shadowElevation = 10.dp,
                    modifier = Modifier.fillMaxSize().clickable {
                        scope.launch {
                            pagerState.animateScrollToPage(page, animationSpec = spring(dampingRatio = Spring.DampingRatioLowBouncy, stiffness = Spring.StiffnessMediumLow))
                        }
                    },
                ) {
                    Image(
                        bitmap = game.icon,
                        contentDescription = game.label,
                        modifier = Modifier.padding(16.dp).fillMaxSize().clip(RoundedCornerShape(22.dp)),
                    )
                }
            }
        }
    }

    // The name slides in from the side the carousel moved toward.
    AnimatedContent(
        targetState = pagerState.currentPage,
        transitionSpec = {
            val direction = if (targetState > initialState) 1 else -1
            (slideInHorizontally { it / 3 * direction } + fadeIn()) togetherWith
                (slideOutHorizontally { -it / 3 * direction } + fadeOut())
        },
        label = "centeredGameName",
        modifier = Modifier.padding(top = 12.dp, start = 24.dp, end = 24.dp),
    ) { page ->
        Text(
            games[page % games.size].label,
            style = MaterialTheme.typography.headlineSmall,
            color = colors.onBackground,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
    // The buttons dip and fade while the carousel moves, and return when it settles.
    Row(
        horizontalArrangement = Arrangement.spacedBy(20.dp),
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier.padding(top = 20.dp).graphicsLayer {
            alpha = 1f - .6f * swipe
            translationY = swipe * 12.dp.toPx()
            val scale = 1f - .08f * swipe
            scaleX = scale
            scaleY = scale
        },
    ) {
        FilledTonalIconButton(onClick = { onGameSettings(centered.packageName) }, modifier = Modifier.size(52.dp)) {
            Icon(Icons.Default.Tune, contentDescription = stringResource(R.string.home_game_settings))
        }
        FilledIconButton(
            onClick = { onPlay(centered.packageName) },
            enabled = !starting,
            modifier = Modifier.size(68.dp),
        ) {
            if (starting) {
                CircularProgressIndicator(Modifier.size(28.dp), color = colors.onPrimary, strokeWidth = 3.dp)
            } else {
                Icon(Icons.Default.PlayArrow, contentDescription = stringResource(R.string.home_play), modifier = Modifier.size(36.dp))
            }
        }
        FilledTonalIconButton(onClick = onExit, modifier = Modifier.size(52.dp)) {
            Icon(Icons.AutoMirrored.Filled.ExitToApp, contentDescription = stringResource(R.string.home_exit))
        }
    }
    error?.let {
        Text(
            stringResource(R.string.virtual_app_error, it),
            color = colors.error,
            style = MaterialTheme.typography.bodySmall,
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(16.dp),
        )
    }
}
