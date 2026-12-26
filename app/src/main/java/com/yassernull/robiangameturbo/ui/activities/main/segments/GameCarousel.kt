// The games on the home screen, in a carousel where the centered one is large
package com.yassernull.robiangameturbo.ui.activities.main.segments

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.Image
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraintsScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.PageSize
import androidx.compose.foundation.pager.PagerDefaults
import androidx.compose.foundation.pager.PagerSnapDistance
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.key
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.LayoutCoordinates
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.ui.components.launchRing
import kotlinx.coroutines.launch
import kotlin.math.absoluteValue

// Pages in the looping carousel. The pager starts in the middle, so in practice
// the user can swipe forever in both directions.
private const val LOOP_PAGES = 100_000

// With fewer games than this, each game shows once and the carousel stops at the ends.
private const val MIN_GAMES_TO_LOOP = 3

// The most games one fling can pass in the looping carousel.
private const val MAX_FLING_PAGES = 30

// How the carousel settles on a game: smooth, without bouncing past it.
private val SETTLE = spring<Float>(dampingRatio = .9f, stiffness = Spring.StiffnessLow)

// How far a game one place from the middle turns toward it.
private const val TURN_DEGREES = 22f

@Composable
internal fun BoxWithConstraintsScope.gameCarousel(
    games: List<HomeGame>,
    tile: Dp,
    activePackage: String?,
    starting: Boolean,
    error: String?,
    entering: () -> Float,
    onScroll: (Float) -> Unit,
    onPlaced: (LayoutCoordinates) -> Unit,
    onActiveChange: (String) -> Unit,
    onPlay: (String) -> Unit,
    onPlayOnItsOwn: (String) -> Unit,
    onGameSettings: (String?) -> Unit,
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

    LaunchedEffect(pagerState) {
        snapshotFlow { pagerState.currentPage + pagerState.currentPageOffsetFraction }.collect(onScroll)
    }
    // The buttons stay out of reach while a game is opening.
    val opening = entering() > 0f
    // How far the carousel is between two games: 0 when settled, 1 halfway. Read
    // only while drawing, so moving the carousel does not recompose this screen.
    val swipe = { (pagerState.currentPageOffsetFraction.absoluteValue * 2f).coerceAtMost(1f) }

    LaunchedEffect(pagerState, games) {
        snapshotFlow { pagerState.settledPage }.collect { page ->
            onActiveChange(games[page % games.size].packageName)
        }
    }

    // Room for the opening game to grow without being cut.
    val carouselHeight = tile * (1f + LAUNCH_ZOOM) + 4.dp
    Box(Modifier.align(Alignment.Center).offset(y = -CAROUSEL_LIFT).fillMaxWidth()) {
        val side = ((this@gameCarousel.maxWidth - tile) / 2).coerceAtLeast(0.dp)
        HorizontalPager(
            state = pagerState,
            pageSize = PageSize.Fixed(tile),
            contentPadding = PaddingValues(horizontal = side),
            beyondViewportPageCount = 2,
            // A quick swipe flings through several games and slows down on its own;
            // a soft spring with no bounce settles it on a game.
            flingBehavior = PagerDefaults.flingBehavior(
                state = pagerState,
                pagerSnapDistance = PagerSnapDistance.atMost(if (loop) MAX_FLING_PAGES else games.size),
                snapAnimationSpec = SETTLE,
            ),
            modifier = Modifier.fillMaxWidth().height(carouselHeight).onGloballyPositioned(onPlaced),
            verticalAlignment = Alignment.CenterVertically,
        ) { page ->
            val game = games[page % games.size]
            Box(
                Modifier.size(tile).graphicsLayer {
                    // Position of this page from the center, in pages; negative is before it.
                    val offset = page - pagerState.currentPage - pagerState.currentPageOffsetFraction
                    val near = 1f - (offset.absoluteValue.coerceAtMost(2f) / 2f)
                    // The game being opened grows; the others fade away.
                    val opening = entering() * near
                    val scale = (.55f + .45f * near) * (1f + LAUNCH_ZOOM * opening)
                    scaleX = scale
                    scaleY = scale
                    // The games turn to face the middle as they pass, like cards on a wheel.
                    rotationY = (offset.coerceIn(-2f, 2f) * -TURN_DEGREES) * (1f - opening)
                    cameraDistance = 12f * density
                    alpha = (.3f + .7f * near) * (1f - entering() * (1f - near))
                },
                contentAlignment = Alignment.Center,
            ) {
                // The icon alone, with no tile or background behind it.
                Image(
                    bitmap = game.icon,
                    contentDescription = game.label,
                    modifier = Modifier
                        .padding(8.dp)
                        .fillMaxSize()
                        .clip(RoundedCornerShape(26.dp))
                        .clickable {
                            scope.launch {
                                pagerState.animateScrollToPage(page, animationSpec = SETTLE)
                            }
                        },
                )
            }
        }
        // Drawn over the pager, which would clip a ring this wide.
        if (entering() > 0f) {
            launchRing(
                radius = tile / 2 * (1f + LAUNCH_ZOOM) + 14.dp,
                visibility = entering,
                modifier = Modifier.matchParentSize(),
            )
        }
    }

    // Under the carousel: the name and any error.
    Column(
        Modifier.align(Alignment.TopCenter).padding(top = (maxHeight + carouselHeight) / 2 - CAROUSEL_LIFT),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        // Only the selected game has a name under it. It fades out while the
        // carousel moves and fades in once a game settles in the center.
        val selectedName = if (pagerState.isScrollInProgress) null else games[pagerState.settledPage % games.size].label
        AnimatedContent(
            targetState = selectedName,
            transitionSpec = { fadeIn(tween(320)) togetherWith fadeOut(tween(180)) },
            label = "selectedGameName",
            modifier = Modifier.padding(top = 4.dp, start = 24.dp, end = 24.dp),
        ) { name ->
            Text(
                // An empty line keeps the space, so an error below does not jump.
                name.orEmpty(),
                style = MaterialTheme.typography.headlineSmall,
                color = colors.onBackground,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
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
    // The buttons sit near the bottom. They dip and fade while the carousel
    // moves, and return when it settles.
    homeButtons(
        selected = if (pagerState.isScrollInProgress) null else games[pagerState.settledPage % games.size].packageName,
        starting = starting,
        opening = opening,
        modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = BUTTONS_BOTTOM_MARGIN).graphicsLayer {
            val moving = swipe()
            alpha = (1f - .6f * moving) * (1f - entering())
            translationY = moving * 6.dp.toPx() + entering() * 24.dp.toPx()
            val scale = 1f - .08f * moving
            scaleX = scale
            scaleY = scale
        },
        onPlay = onPlay,
        onPlayOnItsOwn = onPlayOnItsOwn,
        onGameSettings = onGameSettings,
        onExit = onExit,
    )
}
