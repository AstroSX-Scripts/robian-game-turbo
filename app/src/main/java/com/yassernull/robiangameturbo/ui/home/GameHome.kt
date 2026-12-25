package com.yassernull.robiangameturbo.ui.home

import android.os.SystemClock
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.BoxWithConstraintsScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.PageSize
import androidx.compose.foundation.pager.PagerDefaults
import androidx.compose.foundation.pager.PagerSnapDistance
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ExitToApp
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.LayoutCoordinates
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.LineHeightStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.absoluteValue
import kotlin.math.round

data class HomeGame(val packageName: String, val label: String, val icon: ImageBitmap)

// Pages in the looping carousel. The pager starts in the middle, so in practice
// the user can swipe forever in both directions.
private const val LOOP_PAGES = 100_000

// With fewer games than this, each game shows once and the carousel stops at the ends.
private const val MIN_GAMES_TO_LOOP = 3

// The most games one fling can pass in the looping carousel.
private const val MAX_FLING_PAGES = 30
private val MAX_TILE_SIZE = 128.dp
private val MIN_TILE_SIZE = 72.dp

// Height of everything around the centered games (the name and the buttons
// below them, and the same room mirrored above), so the icons shrink to fit a
// short landscape screen.
private val HOME_CHROME_HEIGHT = 244.dp

// Gap between the buttons and the bottom of the screen.
private val BUTTONS_BOTTOM_MARGIN = 12.dp

// How far the games sit above the screen's middle, so their name stays clear
// of the buttons at the bottom.
private val CAROUSEL_LIFT = 36.dp

// Gap between the top bar and the screen's sides.
private val TOP_BAR_MARGIN = 8.dp

private const val TEST_TAPS = 3
private const val TEST_TAP_WINDOW_MS = 700L
private val TEST_TAP_AREA = 72.dp

// How much larger the centered game grows while it starts.
private const val LAUNCH_ZOOM = .2f

// If the game's window has not covered the home screen by then, the launch
// animation stops so the screen is usable again.
private const val LAUNCH_TIMEOUT_MS = 45_000L

// Pause between pressing Play and opening the game, so the launch animation shows.
private const val LAUNCH_DELAY_MS = 200L

/**
 * Home screen: a moving background, the selected games in a horizontal
 * carousel where the centered game is large and the others shrink and fade with
 * distance, and under it Game settings, Play and Exit. The app's own settings
 * are in the menu of the game settings screen.
 */
@Composable
fun gameHome(
    games: List<HomeGame>,
    activePackage: String?,
    starting: Boolean,
    error: String?,
    onActiveChange: (String) -> Unit,
    onPlay: (String) -> Unit,
    onGameSettings: (String?) -> Unit,
    onAddGames: () -> Unit,
    onExit: () -> Unit,
    onTestScreen: () -> Unit,
    /** Null where this phone cannot patch games. */
    onPatchGame: (() -> Unit)?,
) {
    val colors = MaterialTheme.colorScheme
    var scroll by remember { mutableFloatStateOf(0f) }
    // The game being opened. A 32-bit game can take a while before its window
    // appears, so the home screen keeps animating until the game covers it.
    var launching by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(error) { if (error != null) launching = null }
    LaunchedEffect(launching) {
        if (launching != null) {
            delay(LAUNCH_TIMEOUT_MS)
            launching = null
        }
    }
    // 0 on the home screen, 1 once the game being opened has taken the stage.
    val entrance = remember { Animatable(0f) }
    val entering by entrance.asState()
    LaunchedEffect(launching) {
        entrance.animateTo(if (launching != null) 1f else 0f, tween(650, easing = FastOutSlowInEasing))
    }
    val taps = rememberTapRippleState()
    val homeScope = rememberCoroutineScope()
    // The game has the screen now, or had it. At once: a hidden screen draws no
    // frames, so a fade would run only when the user comes back.
    onScreenLeft(returned = !starting) {
        launching = null
        homeScope.launch { entrance.snapTo(0f) }
    }
    // The background turns a little as the phone moves.
    val tilt by rememberDeviceTilt()
    // Where the home screen and the carousel are laid out, to put the fabric's
    // gravity well right under the selected game.
    var homeArea by remember { mutableStateOf<LayoutCoordinates?>(null) }
    var carouselArea by remember { mutableStateOf<LayoutCoordinates?>(null) }
    // The well forms once there are games, and deepens as a game opens.
    val hasGames by animateFloatAsState(
        targetValue = if (games.isEmpty()) 0f else 1f,
        animationSpec = tween(900),
        label = "hasGames",
    )
    Box(Modifier.fillMaxSize().backgroundTaps(taps).onGloballyPositioned { homeArea = it }) {
        spacetimeBackground(
            scroll = { scroll },
            focus = {
                val home = homeArea
                val carousel = carouselArea
                if (home != null && carousel != null && home.isAttached && carousel.isAttached) {
                    home.localBoundingBoxOf(carousel).center
                } else {
                    Offset.Unspecified
                }
            },
            gravity = {
                // Full when a game sits in the middle, flat halfway between two games.
                val between = ((scroll - round(scroll)).absoluteValue * 2f).coerceAtMost(1f)
                (1f - between) * hasGames * (1f + .4f * entering)
            },
            tilt = { tilt },
        )
        // The room dims as the game opens.
        Box(Modifier.fillMaxSize().graphicsLayer { alpha = entering }.background(Color.Black.copy(alpha = .55f)))
        tapRipples(taps, Modifier.fillMaxSize())
        // Add and the app name at the top left in either language: right under
        // the status bar and about 8dp from the screen's side. It keeps clear of
        // the system bars only, not of a camera cutout on that side, so it sits as
        // close to the edge as it does on the right.
        CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
            Row(
                Modifier.align(Alignment.TopStart).fillMaxWidth()
                    .windowInsetsPadding(WindowInsets.systemBars.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))
                    .padding(horizontal = TOP_BAR_MARGIN)
                    .graphicsLayer { alpha = 1f - entering },
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Box(
                    Modifier.padding(end = 4.dp).size(24.dp).clip(CircleShape).clickable(onClick = onAddGames),
                    contentAlignment = Alignment.Center,
                ) {
                    Icon(Icons.Default.Add, contentDescription = stringResource(R.string.add_apps), tint = colors.onBackground)
                }
                Text(
                    stringResource(R.string.app_name),
                    // No space above or below the letters.
                    style = MaterialTheme.typography.titleLarge.copy(
                        lineHeightStyle = LineHeightStyle(LineHeightStyle.Alignment.Center, LineHeightStyle.Trim.Both),
                    ),
                    color = colors.onBackground,
                    maxLines = 1,
                )
                Spacer(Modifier.weight(1f))
                if (onPatchGame != null) {
                    FilledTonalButton(
                        onClick = onPatchGame,
                        enabled = launching == null,
                        contentPadding = PaddingValues(horizontal = 14.dp),
                        modifier = Modifier.padding(top = 4.dp).height(36.dp),
                    ) {
                        Icon(Icons.Default.Build, contentDescription = null, modifier = Modifier.padding(end = 8.dp).size(16.dp))
                        Text(stringResource(R.string.patch_title), maxLines = 1)
                    }
                }
            }
        }
        BoxWithConstraints(Modifier.fillMaxSize().safeDrawingPadding()) {
            val tile = ((maxHeight - HOME_CHROME_HEIGHT) / (1f + LAUNCH_ZOOM)).coerceIn(MIN_TILE_SIZE, MAX_TILE_SIZE)
            // The games sit a little above the middle of the screen, their name below
            // them and the buttons at the bottom.
            if (games.isEmpty()) {
                emptyHome(tile, onAddGames, onGameSettings, onExit)
            } else {
                gameCarousel(
                    games, tile, activePackage, starting, error, { entering }, { scroll = it }, { carouselArea = it }, onActiveChange,
                    onPlay = { game ->
                        launching = game
                        homeScope.launch {
                            delay(LAUNCH_DELAY_MS)
                            onPlay(game)
                        }
                    },
                    onGameSettings, onExit,
                )
            }
        }
        CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
            Box(
                Modifier.align(Alignment.BottomEnd).size(TEST_TAP_AREA).pointerInput(onTestScreen) {
                    var taps = 0
                    var last = 0L
                    detectTapGestures {
                        val now = SystemClock.uptimeMillis()
                        taps = if (now - last <= TEST_TAP_WINDOW_MS) taps + 1 else 1
                        last = now
                        if (taps >= TEST_TAPS) {
                            taps = 0
                            onTestScreen()
                        }
                    }
                },
            )
        }
    }
}

@Composable
private fun BoxWithConstraintsScope.emptyHome(tile: Dp, onAddGames: () -> Unit, onGameSettings: (String?) -> Unit, onExit: () -> Unit) {
    // The Add tile takes the place of the games, right in the middle.
    Surface(
        onClick = onAddGames,
        shape = RoundedCornerShape(32.dp),
        color = MaterialTheme.colorScheme.surface.copy(alpha = .6f),
        shadowElevation = 8.dp,
        modifier = Modifier.align(Alignment.Center).offset(y = -CAROUSEL_LIFT).size(tile),
    ) {
        Box(contentAlignment = Alignment.Center) {
            Icon(Icons.Default.Add, contentDescription = stringResource(R.string.add_apps), modifier = Modifier.size(48.dp))
        }
    }
    Column(
        Modifier.align(Alignment.TopCenter).padding(top = (maxHeight + tile) / 2 - CAROUSEL_LIFT),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Text(
            stringResource(R.string.home_empty),
            style = MaterialTheme.typography.bodyLarge,
            color = MaterialTheme.colorScheme.onBackground,
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(24.dp),
        )
    }
    // No game to select yet: Play stays gray and the game settings open locked.
    homeButtons(
        selected = null,
        starting = false,
        opening = false,
        onPlay = {},
        onGameSettings = onGameSettings,
        onExit = onExit,
        modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = BUTTONS_BOTTOM_MARGIN),
    )
}

@Composable
private fun BoxWithConstraintsScope.gameCarousel(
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
    // How far the carousel is between two games: 0 when settled, 1 halfway.
    val swipe = (pagerState.currentPageOffsetFraction.absoluteValue * 2f).coerceAtMost(1f)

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
            // a soft spring settles it on a game.
            flingBehavior = PagerDefaults.flingBehavior(
                state = pagerState,
                pagerSnapDistance = PagerSnapDistance.atMost(if (loop) MAX_FLING_PAGES else games.size),
                snapAnimationSpec = spring(dampingRatio = Spring.DampingRatioLowBouncy, stiffness = Spring.StiffnessMediumLow),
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
                                pagerState.animateScrollToPage(page, animationSpec = spring(dampingRatio = Spring.DampingRatioLowBouncy, stiffness = Spring.StiffnessMediumLow))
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
            alpha = (1f - .6f * swipe) * (1f - entering())
            translationY = swipe * 6.dp.toPx() + entering() * 24.dp.toPx()
            val scale = 1f - .08f * swipe
            scaleX = scale
            scaleY = scale
        },
        onPlay = onPlay,
        onGameSettings = onGameSettings,
        onExit = onExit,
    )
}

/**
 * Game settings, Play and Exit. With no game selected (none added yet, or the
 * carousel still moving), Play turns gray, and its color changes smoothly, and
 * Game settings opens with every game setting locked.
 */
@Composable
private fun homeButtons(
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
            modifier = Modifier.size(68.dp),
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
