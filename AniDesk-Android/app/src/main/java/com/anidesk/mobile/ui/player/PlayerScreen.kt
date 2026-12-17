package com.anidesk.mobile.ui.player

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color as AndroidColor
import android.net.Uri
import android.view.View
import android.view.WindowManager
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.webkit.JavaScriptReplyProxy
import androidx.webkit.WebMessageCompat
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import com.anidesk.mobile.data.AgeDetail
import com.anidesk.mobile.data.AgeEpisode
import com.anidesk.mobile.data.AgeUrls
import kotlinx.coroutines.delay
import java.util.Locale

private val PlayerBg = Color(0xFF080B11)
private val PlayerPanel = Color(0xFF121822)
private val PlayerPanelSoft = Color(0xFF192230)
private val PlayerBorder = Color(0xFF283140)
private val PlayerAccent = Color(0xFF79E2D6)
private val PlayerText = Color(0xFFEBF1F7)
private val PlayerMutedText = Color(0xFF9BA9BB)
private val PlayerWarn = Color(0xFFFFBF77)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PlayerScreen(
    request: PlayerRequest,
    onClose: () -> Unit,
) {
    val viewModel: PlayerViewModel = viewModel(key = "player_${request.sessionId}")
    val state by viewModel.state.collectAsState()
    val context = LocalContext.current
    val density = LocalDensity.current
    val configuration = LocalConfiguration.current
    val wideTransport = configuration.screenWidthDp >= 480
    val activity = remember(context) { findActivity(context) }
    var immersive by remember { mutableStateOf(false) }
    var controlsVisible by remember { mutableStateOf(true) }
    var interactionTick by remember { mutableIntStateOf(0) }
    val webViewHolder = remember { mutableStateOf<WebView?>(null) }
    var showEpisodes by remember { mutableStateOf(false) }
    var showLines by remember { mutableStateOf(false) }
    var showInfo by remember { mutableStateOf(false) }
    var showAddLink by remember { mutableStateOf(false) }
    var topBarHeightPx by remember { mutableIntStateOf(0) }
    var bottomBarHeightPx by remember { mutableIntStateOf(0) }

    val finish: () -> Unit = {
        viewModel.onLeave()
        onClose()
    }
    val wakeControls: () -> Unit = {
        controlsVisible = true
        interactionTick++
    }
    val applyFullscreen: (Boolean) -> Unit = { enabled ->
        immersive = enabled
        setImmersive(activity, enabled)
        controlsVisible = true
        interactionTick++
    }
    val openExternal: () -> Unit = {
        viewModel.currentOpenUrl()?.let { openInBrowser(context, it) }
    }

    BackHandler {
        if (immersive) applyFullscreen(false) else finish()
    }

    LaunchedEffect(request) { viewModel.start(request) }

    DisposableEffect(Unit) {
        activity?.window?.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        onDispose {
            viewModel.onLeave()
            activity?.window?.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            setImmersive(activity, false)
            webViewHolder.value?.let { view ->
                runCatching {
                    view.stopLoading()
                    view.loadUrl("about:blank")
                    view.destroy()
                }
            }
        }
    }

    LaunchedEffect(state.pageUrl, state.shellIframeUrl, state.loadNonce, webViewHolder.value) {
        val view = webViewHolder.value
        val url = state.pageUrl
        if (view != null && url != null) {
            val iframeUrl = state.shellIframeUrl
            if (iframeUrl != null) {
                view.loadDataWithBaseURL(
                    url,
                    buildPlayerShellHtml(iframeUrl),
                    "text/html",
                    "utf-8",
                    url,
                )
            } else {
                view.loadUrl(url)
            }
        }
    }

    // 点击视频画面：全屏且控制栏已隐藏时先唤出控制栏；其余情况与 PC 端一致，切换播放/暂停。
    LaunchedEffect(state.tapCount) {
        if (state.tapCount == 0) return@LaunchedEffect
        if (immersive && !controlsVisible) {
            controlsVisible = true
            interactionTick++
        } else {
            viewModel.togglePlayPause()
            controlsVisible = true
            interactionTick++
        }
    }

    val shouldAutoHide = immersive && controlsVisible && state.hasMedia && !state.paused &&
        !state.switchingEpisode && !state.waitingNow && state.videoError == 0 &&
        !showEpisodes && !showLines && !showInfo
    LaunchedEffect(immersive, controlsVisible, interactionTick, shouldAutoHide) {
        if (shouldAutoHide) {
            delay(3500)
            controlsVisible = false
        }
    }

    Box(modifier = Modifier.fillMaxSize().background(PlayerBg)) {
        val pageUrl = state.pageUrl
        if (pageUrl != null) {
            val topPad = if (immersive) 0.dp else with(density) { topBarHeightPx.toDp() }
            val bottomPad = if (immersive) 0.dp else with(density) { bottomBarHeightPx.toDp() }
            AndroidView(
                factory = { ctx ->
                    createPlayerWebView(ctx, viewModel).also { webViewHolder.value = it }
                },
                modifier = Modifier
                    .fillMaxSize()
                    .padding(top = topPad, bottom = bottomPad),
            )

            val onPlayPage = state.shellIframeUrl != null ||
                (state.currentEpisode > 0 && AgeUrls.parsePlay(state.currentUrl.orEmpty()) != null)
            val loadingPlayer = state.switchingEpisode ||
                (onPlayPage && !state.hasMedia && state.pageError == null && state.videoError == 0)

            if (loadingPlayer) {
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .background(if (state.switchingEpisode) Color.Black.copy(alpha = 0.78f) else PlayerBg)
                        .clickable(
                            interactionSource = remember { MutableInteractionSource() },
                            indication = null,
                            onClick = {},
                        ),
                    contentAlignment = Alignment.Center,
                ) {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        CircularProgressIndicator(color = PlayerAccent, strokeWidth = 3.dp)
                        Spacer(Modifier.size(12.dp))
                        Text(
                            text = state.statusText,
                            style = MaterialTheme.typography.bodyMedium,
                            color = PlayerText.copy(alpha = 0.86f),
                            textAlign = TextAlign.Center,
                            modifier = Modifier.padding(horizontal = 24.dp),
                        )
                    }
                }
            }

            if (state.hasMedia && state.waitingNow && !state.paused && !loadingPlayer && state.videoError == 0) {
                Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    CircularProgressIndicator(
                        modifier = Modifier.size(34.dp),
                        color = PlayerAccent,
                        strokeWidth = 3.dp,
                    )
                }
            }

            // 播放页载入失败提示
            state.pageError?.let { error ->
                PlayerErrorCard(
                    title = "播放页载入失败",
                    message = error,
                    modifier = Modifier.align(Alignment.Center).padding(24.dp),
                    onRetry = { viewModel.reloadPage() },
                    onSwitchLine = if (state.detail?.lines?.any { it.episodes.isNotEmpty() } == true) {
                        { showLines = true }
                    } else null,
                    onOpenExternal = openExternal,
                )
            }

            // 视频元素报错提示
            if (state.pageError == null && state.videoError > 0 && !state.switchingEpisode) {
                PlayerErrorCard(
                    title = "视频播放出错",
                    message = "错误代码 ${state.videoError}，可以重试或换一条线路",
                    modifier = Modifier.align(Alignment.Center).padding(24.dp),
                    onRetry = { viewModel.reloadPage() },
                    onSwitchLine = if (state.detail?.lines?.any { it.episodes.isNotEmpty() } == true) {
                        { showLines = true }
                    } else null,
                    onOpenExternal = openExternal,
                )
            }

            if (!immersive || controlsVisible) {
                // 顶部栏（PC 端风格：标题 + 状态 + 选集/线路/信息/原网页）
                PlayerTopBar(
                    state = state,
                    immersive = immersive,
                    modifier = Modifier
                        .align(Alignment.TopCenter)
                        .onSizeChanged { if (!immersive) topBarHeightPx = it.height },
                    onBack = { if (immersive) applyFullscreen(false) else finish() },
                    onReload = {
                        wakeControls()
                        viewModel.reloadPage()
                    },
                    onOpenExternal = {
                        wakeControls()
                        openExternal()
                    },
                    onOpenEpisodes = {
                        wakeControls()
                        showEpisodes = true
                    },
                    onOpenLines = {
                        wakeControls()
                        showLines = true
                    },
                    onOpenInfo = {
                        wakeControls()
                        showInfo = true
                    },
                    onExitFullscreen = { applyFullscreen(false) },
                )

                // 底部控制栏（进度条 + 播放/上下集/±10 秒/时间/静音/全屏，全屏时自动隐藏）
                val episodes = currentLineEpisodes(state.detail, state.currentLine)
                val currentIndex = episodes.indexOfFirst { it.episode == state.currentEpisode }
                val previousEpisode = if (currentIndex >= 0) episodes.getOrNull(currentIndex - 1)?.episode else null
                val nextEpisode = if (currentIndex >= 0) episodes.getOrNull(currentIndex + 1)?.episode else null
                PlayerTransportBar(
                    state = state,
                    immersive = immersive,
                    wide = wideTransport,
                    previousEpisode = previousEpisode,
                    nextEpisode = nextEpisode,
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .onSizeChanged { if (!immersive) bottomBarHeightPx = it.height },
                    onPrevious = {
                        wakeControls()
                        previousEpisode?.let { viewModel.navigateToEpisode(it) }
                    },
                    onNext = {
                        wakeControls()
                        nextEpisode?.let { viewModel.navigateToEpisode(it) }
                    },
                    onTogglePlay = {
                        wakeControls()
                        viewModel.togglePlayPause()
                    },
                    onSeekTo = { target ->
                        wakeControls()
                        viewModel.seekTo(target)
                    },
                    onSeekBy = { delta ->
                        wakeControls()
                        viewModel.seekBy(delta)
                    },
                    onToggleMute = {
                        wakeControls()
                        viewModel.toggleMute()
                    },
                    onToggleFullscreen = { applyFullscreen(!immersive) },
                )
            }
        } else {
            // 正在匹配片源 / 准备播放 / 出错
            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .background(Color(0xFF101216))
                    .then(if (immersive) Modifier else Modifier.statusBarsPadding())
                    .then(if (immersive) Modifier else Modifier.navigationBarsPadding()),
            ) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 4.dp, vertical = 4.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    IconButton(onClick = finish) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "返回", tint = PlayerText)
                    }
                    Text(
                        text = state.title,
                        color = PlayerText,
                        style = MaterialTheme.typography.titleMedium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f),
                    )
                    TextButton(onClick = {
                        applyFullscreen(!immersive)
                    }) {
                        Text(if (immersive) "退出全屏" else "全屏", color = PlayerText)
                    }
                }

                Box(
                    modifier = Modifier.fillMaxWidth().weight(1f),
                    contentAlignment = Alignment.Center,
                ) {
                    val error = state.error
                    when {
                        error != null -> Column(
                            modifier = Modifier.padding(24.dp),
                            horizontalAlignment = Alignment.CenterHorizontally,
                        ) {
                            Text("无法开始播放", style = MaterialTheme.typography.titleMedium, color = PlayerText)
                            Spacer(Modifier.size(8.dp))
                            Text(
                                text = error,
                                style = MaterialTheme.typography.bodyMedium,
                                color = PlayerText.copy(alpha = 0.78f),
                                textAlign = TextAlign.Center,
                            )
                            Spacer(Modifier.size(16.dp))
                            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                Button(onClick = { viewModel.retryStart() }) { Text("重试查找") }
                                OutlinedButton(
                                    onClick = { showAddLink = true },
                                    colors = ButtonDefaults.outlinedButtonColors(contentColor = PlayerText),
                                ) { Text("手动添加地址") }
                                state.fallbackOpenUrl?.let { openUrl ->
                                    OutlinedButton(
                                        onClick = { openInBrowser(context, openUrl) },
                                        colors = ButtonDefaults.outlinedButtonColors(contentColor = PlayerText),
                                    ) { Text("用浏览器打开") }
                                }
                            }
                            state.syncWarning?.let { warning ->
                                Spacer(Modifier.size(12.dp))
                                Text(
                                    text = warning,
                                    style = MaterialTheme.typography.labelSmall,
                                    color = PlayerText.copy(alpha = 0.55f),
                                    textAlign = TextAlign.Center,
                                )
                            }
                        }
                        state.linking || state.matching -> Column(
                            horizontalAlignment = Alignment.CenterHorizontally,
                        ) {
                            CircularProgressIndicator(color = PlayerAccent)
                            Spacer(Modifier.size(12.dp))
                            Text(
                                text = if (state.matching) "正在查找 AGE 片源…" else state.statusText,
                                style = MaterialTheme.typography.bodyMedium,
                                color = PlayerText.copy(alpha = 0.78f),
                            )
                        }
                        else -> Text(
                            text = state.statusText,
                            style = MaterialTheme.typography.bodyMedium,
                            color = PlayerText.copy(alpha = 0.78f),
                        )
                    }
                }
            }
        }
    }

    if (showEpisodes) {
        EpisodePickerSheet(
            detail = state.detail,
            currentLine = state.currentLine,
            currentEpisode = state.currentEpisode,
            onDismiss = { showEpisodes = false },
            onSelect = { ep, line ->
                showEpisodes = false
                wakeControls()
                viewModel.navigateToEpisode(ep, line)
            },
        )
    }

    if (showLines) {
        LinePickerSheet(
            detail = state.detail,
            currentLine = state.currentLine,
            currentEpisode = state.currentEpisode,
            onDismiss = { showLines = false },
            onSelect = { line, ep ->
                showLines = false
                wakeControls()
                if (line != state.currentLine || ep != state.currentEpisode) {
                    viewModel.navigateToEpisode(ep, line)
                }
            },
        )
    }

    if (showInfo) {
        PlayerInfoSheet(state = state, onDismiss = { showInfo = false })
    }

    if (showAddLink) {
        AddPlaybackLinkDialog(
            onDismiss = { showAddLink = false },
            onSave = { name, url ->
                val error = viewModel.addManualLinkAndRetry(name, url)
                if (error == null) showAddLink = false
                error
            },
        )
    }
}

@Composable
private fun PlayerTopBar(
    state: PlayerUiState,
    immersive: Boolean,
    modifier: Modifier = Modifier,
    onBack: () -> Unit,
    onReload: () -> Unit,
    onOpenExternal: () -> Unit,
    onOpenEpisodes: () -> Unit,
    onOpenLines: () -> Unit,
    onOpenInfo: () -> Unit,
    onExitFullscreen: () -> Unit,
) {
    val barColor = if (immersive) Color.Black.copy(alpha = 0.72f) else PlayerPanel
    val trouble = state.videoError > 0 || state.waitingMs >= 6000.0
    val meta = buildString {
        if (state.currentEpisode > 0) append("第 ${state.currentEpisode} 集")
        state.currentLine?.let { line ->
            if (isNotEmpty()) append(" · ")
            append("线路 $line")
        }
    }
    val subtitle = when {
        trouble && state.hasMedia -> "播放不畅 · 点「线路」换线或重试"
        state.statusText.isNotBlank() -> listOf(meta, state.statusText).filter { it.isNotBlank() }.joinToString(" · ")
        else -> meta
    }
    val hasLines = state.detail?.lines?.any { it.episodes.isNotEmpty() } == true

    Column(
        modifier = modifier
            .fillMaxWidth()
            .background(barColor)
            .statusBarsPadding(),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(start = 2.dp, end = 6.dp, top = 2.dp, bottom = 2.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            IconButton(onClick = onBack) {
                Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "返回", tint = PlayerText)
            }
            Column(modifier = Modifier.weight(1f).padding(horizontal = 4.dp)) {
                Text(
                    text = state.title,
                    color = PlayerText,
                    fontSize = 15.sp,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                Text(
                    text = subtitle,
                    color = if (trouble && state.hasMedia) PlayerWarn else PlayerMutedText,
                    fontSize = 11.sp,
                    lineHeight = 14.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            IconButton(onClick = onReload) {
                Icon(
                    Icons.Filled.Refresh,
                    contentDescription = "重新载入",
                    tint = if (state.webLoading) PlayerMutedText else PlayerText,
                )
            }
            PlayerPillButton(
                text = "原网页",
                onClick = onOpenExternal,
                enabled = state.currentUrl != null || state.pageUrl != null,
            )
        }
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(start = 8.dp, end = 8.dp, bottom = 6.dp),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            PlayerPillButton(
                text = if (state.currentEpisode > 0) "第 ${state.currentEpisode} 集" else "选集",
                onClick = onOpenEpisodes,
                enabled = hasLines,
            )
            PlayerPillButton(
                text = state.currentLine?.let { "线路 $it" } ?: "线路",
                onClick = onOpenLines,
                enabled = hasLines,
                warn = trouble && state.hasMedia,
            )
            PlayerPillButton(text = "播放信息", onClick = onOpenInfo)
            if (immersive) {
                PlayerPillButton(text = "退出全屏", onClick = onExitFullscreen)
            }
        }
        if (state.webLoading) {
            LinearProgressIndicator(
                modifier = Modifier.fillMaxWidth().height(2.dp),
                color = PlayerAccent,
                trackColor = PlayerBorder,
            )
        }
        state.notice?.let { notice -> OverlayNotice(text = notice) }
        state.syncWarning?.let { warning -> OverlayNotice(text = warning, isWarning = true) }
    }
}

@Composable
private fun PlayerTransportBar(
    state: PlayerUiState,
    immersive: Boolean,
    wide: Boolean,
    previousEpisode: Int?,
    nextEpisode: Int?,
    modifier: Modifier = Modifier,
    onPrevious: () -> Unit,
    onNext: () -> Unit,
    onTogglePlay: () -> Unit,
    onSeekTo: (Double) -> Unit,
    onSeekBy: (Double) -> Unit,
    onToggleMute: () -> Unit,
    onToggleFullscreen: () -> Unit,
) {
    val barColor = if (immersive) PlayerPanel.copy(alpha = 0.95f) else PlayerPanel
    val duration = state.duration.coerceAtLeast(0.0)
    val seekEnabled = state.hasMedia && duration > 0.0 && !state.switchingEpisode
    var sliderValue by remember { mutableStateOf<Float?>(null) }
    val shownPosition = (sliderValue?.toDouble() ?: state.position).coerceIn(0.0, duration.coerceAtLeast(0.0))
    val controlsEnabled = state.hasMedia && !state.switchingEpisode

    Column(
        modifier = modifier
            .fillMaxWidth()
            .background(barColor)
            .navigationBarsPadding()
            .padding(horizontal = 8.dp, vertical = 2.dp),
    ) {
        Slider(
            value = shownPosition.toFloat().coerceIn(0f, duration.coerceAtLeast(1.0).toFloat()),
            onValueChange = { value -> sliderValue = value },
            onValueChangeFinished = {
                val target = sliderValue?.toDouble()
                sliderValue = null
                if (target != null) onSeekTo(target)
            },
            enabled = seekEnabled,
            valueRange = 0f..duration.coerceAtLeast(1.0).toFloat(),
            colors = SliderDefaults.colors(
                thumbColor = PlayerAccent,
                activeTrackColor = PlayerAccent,
                inactiveTrackColor = PlayerBorder,
                disabledThumbColor = PlayerMutedText.copy(alpha = 0.35f),
                disabledActiveTrackColor = PlayerBorder,
                disabledInactiveTrackColor = PlayerPanelSoft,
            ),
            modifier = Modifier.fillMaxWidth(),
        )
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(2.dp),
        ) {
            Surface(
                onClick = onTogglePlay,
                enabled = controlsEnabled,
                shape = CircleShape,
                color = if (controlsEnabled) PlayerAccent else PlayerPanelSoft,
                modifier = Modifier.size(42.dp),
            ) {
                Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    PlayPauseGlyph(
                        playing = !state.paused && controlsEnabled,
                        tint = if (controlsEnabled) PlayerBg else PlayerMutedText.copy(alpha = 0.55f),
                        modifier = Modifier.size(20.dp),
                    )
                }
            }
            PlayerGlyphButton(
                enabled = previousEpisode != null && !state.switchingEpisode,
                onClick = onPrevious,
                contentDescription = "上一集",
            ) {
                SkipGlyph(
                    forward = false,
                    tint = if (previousEpisode != null && !state.switchingEpisode) PlayerText else PlayerMutedText.copy(alpha = 0.35f),
                    modifier = Modifier.size(20.dp),
                )
            }
            PlayerGlyphButton(
                enabled = nextEpisode != null && !state.switchingEpisode,
                onClick = onNext,
                contentDescription = "下一集",
            ) {
                SkipGlyph(
                    forward = true,
                    tint = if (nextEpisode != null && !state.switchingEpisode) PlayerText else PlayerMutedText.copy(alpha = 0.35f),
                    modifier = Modifier.size(20.dp),
                )
            }
            if (wide) {
                PlayerPillButton(
                    text = "−10 秒",
                    onClick = { onSeekBy(-10.0) },
                    enabled = controlsEnabled,
                )
                PlayerPillButton(
                    text = "+10 秒",
                    onClick = { onSeekBy(10.0) },
                    enabled = controlsEnabled,
                )
            }
            Text(
                text = "${formatClock(shownPosition)} / ${formatClock(duration)}",
                color = PlayerText.copy(alpha = if (state.hasMedia) 0.9f else 0.5f),
                fontSize = 12.sp,
                maxLines = 1,
                textAlign = TextAlign.Center,
                modifier = Modifier.weight(1f),
            )
            PlayerGlyphButton(
                enabled = controlsEnabled,
                onClick = onToggleMute,
                contentDescription = if (state.muted) "取消静音" else "静音",
            ) {
                VolumeGlyph(
                    muted = state.muted || state.volume <= 0.0,
                    tint = if (controlsEnabled) PlayerText else PlayerMutedText.copy(alpha = 0.35f),
                    modifier = Modifier.size(21.dp),
                )
            }
            PlayerGlyphButton(
                enabled = true,
                onClick = onToggleFullscreen,
                contentDescription = if (immersive) "退出全屏" else "全屏",
            ) {
                FullscreenGlyph(
                    exit = immersive,
                    tint = PlayerText,
                    modifier = Modifier.size(20.dp),
                )
            }
        }
    }
}

@Composable
private fun PlayerPillButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    selected: Boolean = false,
    warn: Boolean = false,
) {
    val fill = when {
        selected && enabled -> PlayerAccent
        !enabled -> PlayerPanelSoft.copy(alpha = 0.45f)
        warn -> Color(0xFF3A2A16)
        else -> PlayerPanelSoft
    }
    val ink = when {
        selected && enabled -> PlayerBg
        !enabled -> PlayerMutedText.copy(alpha = 0.42f)
        warn -> PlayerWarn
        else -> PlayerText
    }
    Surface(
        onClick = onClick,
        enabled = enabled,
        modifier = modifier,
        shape = RoundedCornerShape(8.dp),
        color = fill,
        contentColor = ink,
        border = BorderStroke(1.dp, if (selected && enabled) PlayerAccent else PlayerBorder),
    ) {
        Text(
            text = text,
            fontSize = 12.sp,
            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Medium,
            maxLines = 1,
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 7.dp),
        )
    }
}

@Composable
private fun PlayerGlyphButton(
    enabled: Boolean,
    onClick: () -> Unit,
    contentDescription: String,
    content: @Composable () -> Unit,
) {
    Surface(
        onClick = onClick,
        enabled = enabled,
        shape = RoundedCornerShape(8.dp),
        color = Color.Transparent,
        modifier = Modifier.size(40.dp),
    ) {
        Box(
            modifier = Modifier.fillMaxSize(),
            contentAlignment = Alignment.Center,
        ) {
            content()
        }
    }
}

@Composable
private fun PlayPauseGlyph(
    playing: Boolean,
    tint: Color,
    modifier: Modifier = Modifier,
) {
    Canvas(modifier = modifier) {
        if (playing) {
            val barWidth = size.width * 0.22f
            val barHeight = size.height * 0.68f
            val top = (size.height - barHeight) / 2f
            val radius = CornerRadius(2.dp.toPx(), 2.dp.toPx())
            drawRoundRect(
                color = tint,
                topLeft = Offset(size.width * 0.24f, top),
                size = Size(barWidth, barHeight),
                cornerRadius = radius,
            )
            drawRoundRect(
                color = tint,
                topLeft = Offset(size.width * 0.54f, top),
                size = Size(barWidth, barHeight),
                cornerRadius = radius,
            )
        } else {
            val path = Path().apply {
                moveTo(size.width * 0.28f, size.height * 0.16f)
                lineTo(size.width * 0.82f, size.height * 0.5f)
                lineTo(size.width * 0.28f, size.height * 0.84f)
                close()
            }
            drawPath(path, tint)
        }
    }
}

@Composable
private fun SkipGlyph(
    forward: Boolean,
    tint: Color,
    modifier: Modifier = Modifier,
) {
    Canvas(modifier = modifier) {
        val w = size.width
        val h = size.height
        val path = Path()
        if (forward) {
            path.moveTo(w * 0.16f, h * 0.22f)
            path.lineTo(w * 0.60f, h * 0.5f)
            path.lineTo(w * 0.16f, h * 0.78f)
            path.close()
            drawPath(path, tint)
            drawRoundRect(
                color = tint,
                topLeft = Offset(w * 0.68f, h * 0.22f),
                size = Size(w * 0.14f, h * 0.56f),
                cornerRadius = CornerRadius(1.5.dp.toPx(), 1.5.dp.toPx()),
            )
        } else {
            path.moveTo(w * 0.84f, h * 0.22f)
            path.lineTo(w * 0.40f, h * 0.5f)
            path.lineTo(w * 0.84f, h * 0.78f)
            path.close()
            drawPath(path, tint)
            drawRoundRect(
                color = tint,
                topLeft = Offset(w * 0.18f, h * 0.22f),
                size = Size(w * 0.14f, h * 0.56f),
                cornerRadius = CornerRadius(1.5.dp.toPx(), 1.5.dp.toPx()),
            )
        }
    }
}

@Composable
private fun VolumeGlyph(
    muted: Boolean,
    tint: Color,
    modifier: Modifier = Modifier,
) {
    Canvas(modifier = modifier) {
        val w = size.width
        val h = size.height
        val speaker = Path().apply {
            moveTo(w * 0.10f, h * 0.39f)
            lineTo(w * 0.26f, h * 0.39f)
            lineTo(w * 0.46f, h * 0.21f)
            lineTo(w * 0.46f, h * 0.79f)
            lineTo(w * 0.26f, h * 0.61f)
            lineTo(w * 0.10f, h * 0.61f)
            close()
        }
        drawPath(speaker, tint)
        val stroke = Stroke(width = 1.8.dp.toPx(), cap = StrokeCap.Round)
        if (muted) {
            drawLine(tint, Offset(w * 0.62f, h * 0.38f), Offset(w * 0.86f, h * 0.62f), strokeWidth = 1.8.dp.toPx(), cap = StrokeCap.Round)
            drawLine(tint, Offset(w * 0.86f, h * 0.38f), Offset(w * 0.62f, h * 0.62f), strokeWidth = 1.8.dp.toPx(), cap = StrokeCap.Round)
        } else {
            drawArc(
                color = tint,
                startAngle = -48f,
                sweepAngle = 96f,
                useCenter = false,
                topLeft = Offset(w * 0.42f, h * 0.30f),
                size = Size(w * 0.34f, h * 0.40f),
                style = stroke,
            )
            drawArc(
                color = tint,
                startAngle = -45f,
                sweepAngle = 90f,
                useCenter = false,
                topLeft = Offset(w * 0.44f, h * 0.17f),
                size = Size(w * 0.52f, h * 0.66f),
                style = stroke,
            )
        }
    }
}

@Composable
private fun FullscreenGlyph(
    exit: Boolean,
    tint: Color,
    modifier: Modifier = Modifier,
) {
    Canvas(modifier = modifier) {
        val w = size.width
        val h = size.height
        val stroke = 1.7.dp.toPx()
        if (!exit) {
            // 四角向外展开
            drawLine(tint, Offset(w * 0.10f, h * 0.36f), Offset(w * 0.10f, h * 0.10f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.10f, h * 0.10f), Offset(w * 0.36f, h * 0.10f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.90f, h * 0.36f), Offset(w * 0.90f, h * 0.10f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.90f, h * 0.10f), Offset(w * 0.64f, h * 0.10f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.10f, h * 0.64f), Offset(w * 0.10f, h * 0.90f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.10f, h * 0.90f), Offset(w * 0.36f, h * 0.90f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.90f, h * 0.64f), Offset(w * 0.90f, h * 0.90f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.90f, h * 0.90f), Offset(w * 0.64f, h * 0.90f), stroke, StrokeCap.Round)
        } else {
            // 四角向内收拢
            drawLine(tint, Offset(w * 0.38f, h * 0.10f), Offset(w * 0.38f, h * 0.38f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.38f, h * 0.38f), Offset(w * 0.10f, h * 0.38f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.62f, h * 0.10f), Offset(w * 0.62f, h * 0.38f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.62f, h * 0.38f), Offset(w * 0.90f, h * 0.38f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.38f, h * 0.90f), Offset(w * 0.38f, h * 0.62f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.38f, h * 0.62f), Offset(w * 0.10f, h * 0.62f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.62f, h * 0.90f), Offset(w * 0.62f, h * 0.62f), stroke, StrokeCap.Round)
            drawLine(tint, Offset(w * 0.62f, h * 0.62f), Offset(w * 0.90f, h * 0.62f), stroke, StrokeCap.Round)
        }
    }
}

@Composable
private fun PlayerErrorCard(
    title: String,
    message: String,
    modifier: Modifier = Modifier,
    onRetry: () -> Unit,
    onSwitchLine: (() -> Unit)?,
    onOpenExternal: () -> Unit,
) {
    Surface(
        modifier = modifier,
        shape = RoundedCornerShape(14.dp),
        color = Color(0xE61C1F26),
        contentColor = PlayerText,
    ) {
        Column(
            modifier = Modifier.padding(20.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Text(title, style = MaterialTheme.typography.titleMedium, color = PlayerText)
            Spacer(Modifier.size(8.dp))
            Text(
                text = message,
                style = MaterialTheme.typography.bodySmall,
                color = PlayerText.copy(alpha = 0.78f),
                textAlign = TextAlign.Center,
            )
            Spacer(Modifier.size(14.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(onClick = onRetry) { Text("重试") }
                if (onSwitchLine != null) {
                    OutlinedButton(
                        onClick = onSwitchLine,
                        colors = ButtonDefaults.outlinedButtonColors(contentColor = PlayerText),
                    ) { Text("换线") }
                }
                OutlinedButton(
                    onClick = onOpenExternal,
                    colors = ButtonDefaults.outlinedButtonColors(contentColor = PlayerText),
                ) { Text("浏览器打开") }
            }
        }
    }
}

@Composable
private fun OverlayNotice(text: String, isWarning: Boolean = false) {
    val background = if (isWarning) Color(0xE64A2E12) else Color(0xE61F2A38)
    Surface(
        color = background,
        contentColor = PlayerText,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Text(
            text = text,
            style = MaterialTheme.typography.labelSmall,
            color = PlayerText.copy(alpha = 0.9f),
            modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp),
        )
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun EpisodePickerSheet(
    detail: AgeDetail?,
    currentLine: Int?,
    currentEpisode: Int,
    onDismiss: () -> Unit,
    onSelect: (episode: Int, line: Int) -> Unit,
) {
    if (detail == null || detail.lines.none { it.episodes.isNotEmpty() }) return
    val lines = detail.lines.filter { it.episodes.isNotEmpty() }
    var selectedLine by remember(detail, currentLine) {
        mutableStateOf(
            currentLine?.takeIf { ln -> lines.any { it.line == ln } } ?: lines.first().line
        )
    }
    val line = lines.firstOrNull { it.line == selectedLine } ?: lines.first()

    ModalBottomSheet(onDismissRequest = onDismiss) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(start = 16.dp, end = 16.dp, bottom = 24.dp),
        ) {
            Text("选集 · 共 ${line.episodes.size} 集", style = MaterialTheme.typography.titleMedium)
            Spacer(Modifier.size(8.dp))
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                lines.forEach { item ->
                    FilterChip(
                        selected = item.line == line.line,
                        onClick = { selectedLine = item.line },
                        label = { Text("线路 ${item.line} · ${item.episodes.size} 集") },
                    )
                }
            }
            Spacer(Modifier.size(10.dp))
            LazyVerticalGrid(
                columns = GridCells.Adaptive(minSize = 76.dp),
                modifier = Modifier.fillMaxWidth().heightIn(max = 360.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                items(line.episodes, key = { it.episode }) { episode ->
                    val selected = episode.episode == currentEpisode && line.line == currentLine
                    FilterChip(
                        selected = selected,
                        onClick = { onSelect(episode.episode, line.line) },
                        label = {
                            Text(
                                text = String.format(Locale.US, "第%d集", episode.episode),
                                maxLines = 1,
                            )
                        },
                    )
                }
            }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun LinePickerSheet(
    detail: AgeDetail?,
    currentLine: Int?,
    currentEpisode: Int,
    onDismiss: () -> Unit,
    onSelect: (line: Int, episode: Int) -> Unit,
) {
    val lines = detail?.lines?.filter { it.episodes.isNotEmpty() }.orEmpty()
    if (lines.isEmpty()) return
    ModalBottomSheet(onDismissRequest = onDismiss) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(start = 16.dp, end = 16.dp, bottom = 24.dp),
        ) {
            Text("线路", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
            Spacer(Modifier.size(4.dp))
            Text(
                text = if (currentEpisode > 0) "切换线路会打开同一集（第 $currentEpisode 集）" else "选择一条线路开始播放",
                style = MaterialTheme.typography.labelSmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(Modifier.size(10.dp))
            lines.forEach { line ->
                val hasCurrent = currentEpisode <= 0 || line.episodes.any { it.episode == currentEpisode }
                val firstEpisode = line.episodes.minByOrNull { it.episode }?.episode ?: 0
                val targetEpisode = if (currentEpisode > 0) currentEpisode else firstEpisode
                val selected = line.line == currentLine
                Surface(
                    onClick = { onSelect(line.line, targetEpisode) },
                    enabled = hasCurrent && targetEpisode > 0,
                    shape = RoundedCornerShape(10.dp),
                    color = if (selected) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surfaceVariant,
                    contentColor = if (selected) MaterialTheme.colorScheme.onPrimaryContainer else MaterialTheme.colorScheme.onSurfaceVariant,
                    border = BorderStroke(
                        1.dp,
                        if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outlineVariant,
                    ),
                    modifier = Modifier.fillMaxWidth().padding(vertical = 4.dp),
                ) {
                    Row(
                        modifier = Modifier.padding(horizontal = 14.dp, vertical = 12.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                text = "线路 ${line.line}",
                                style = MaterialTheme.typography.bodyMedium,
                                fontWeight = FontWeight.Medium,
                            )
                            Text(
                                text = if (!hasCurrent) {
                                    "缺少第 $currentEpisode 集"
                                } else {
                                    buildString {
                                        append("共 ${line.episodes.size} 集")
                                        if (selected) append(" · 当前")
                                    }
                                },
                                style = MaterialTheme.typography.labelSmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = if (hasCurrent) 0.85f else 0.5f),
                            )
                        }
                        if (selected) {
                            Text(
                                text = "当前",
                                style = MaterialTheme.typography.labelSmall,
                                color = MaterialTheme.colorScheme.primary,
                                fontWeight = FontWeight.SemiBold,
                            )
                        }
                    }
                }
            }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun PlayerInfoSheet(
    state: PlayerUiState,
    onDismiss: () -> Unit,
) {
    val status = when {
        state.videoError > 0 -> "播放错误"
        !state.hasMedia -> "等待视频"
        state.seeking -> "定位中"
        state.waitingNow -> "缓冲中"
        state.paused -> "已暂停"
        else -> "播放中"
    }
    val resolution = if (state.videoWidth > 0 && state.videoHeight > 0) {
        "${state.videoWidth} × ${state.videoHeight}"
    } else {
        "—"
    }
    val bufferAhead = (state.buffered - state.position).coerceAtLeast(0.0)
    val dropRate = if (state.totalFrames > 0) {
        String.format(Locale.US, "%.2f%%", state.droppedFrames * 100.0 / state.totalFrames)
    } else {
        "—"
    }
    val rows = listOf(
        "AGE" to status,
        "分辨率" to resolution,
        "前方缓冲" to if (state.hasMedia) String.format(Locale.US, "%.1f 秒", bufferAhead) else "—",
        "卡顿次数" to if (state.hasMedia) "${state.waits} 次" else "—",
        "累计等待" to if (state.hasMedia) String.format(Locale.US, "%.1f 秒", state.waitMs / 1000.0) else "—",
        "丢帧率" to if (state.hasMedia) dropRate else "—",
    )
    val statusWarn = state.videoError > 0 || state.waitingMs >= 6000.0 || state.waitingNow

    ModalBottomSheet(onDismissRequest = onDismiss) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(start = 16.dp, end = 16.dp, bottom = 24.dp),
        ) {
            Text("播放信息", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
            Spacer(Modifier.size(4.dp))
            Text(
                text = "统计当前视频的播放情况",
                style = MaterialTheme.typography.labelSmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(Modifier.size(12.dp))
            rows.forEachIndexed { index, (label, value) ->
                if (index > 0) {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(1.dp)
                            .background(MaterialTheme.colorScheme.outlineVariant),
                    )
                }
                Row(
                    modifier = Modifier.fillMaxWidth().padding(vertical = 9.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        text = label,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.weight(1f),
                    )
                    Text(
                        text = value,
                        style = MaterialTheme.typography.bodySmall,
                        fontWeight = FontWeight.SemiBold,
                        color = if (index == 0 && statusWarn) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
                    )
                }
            }
        }
    }
}

private fun currentLineEpisodes(detail: AgeDetail?, line: Int?): List<AgeEpisode> {
    if (detail == null) return emptyList()
    val exact = line?.let { ln -> detail.lines.firstOrNull { it.line == ln } }
    return (exact ?: detail.lines.firstOrNull())?.episodes.orEmpty()
}

@SuppressLint("SetJavaScriptEnabled")
private fun createPlayerWebView(context: Context, viewModel: PlayerViewModel): WebView {
    val webView = WebView(context)
    webView.setBackgroundColor(AndroidColor.BLACK)
    with(webView.settings) {
        javaScriptEnabled = true
        domStorageEnabled = true
        databaseEnabled = true
        mediaPlaybackRequiresUserGesture = false
        mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW
        allowFileAccess = false
        allowContentAccess = false
        setSupportMultipleWindows(false)
        setSupportZoom(false)
        builtInZoomControls = false
        displayZoomControls = false
        useWideViewPort = true
        loadWithOverviewMode = true
        userAgentString =
            "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"
    }
    webView.overScrollMode = View.OVER_SCROLL_NEVER
    webView.isVerticalScrollBarEnabled = false
    webView.isHorizontalScrollBarEnabled = false
    webView.webViewClient = object : WebViewClient() {
        override fun shouldOverrideUrlLoading(view: WebView?, request: WebResourceRequest?): Boolean {
            val uri = request?.url ?: return false
            if (request.isForMainFrame == false) return false
            val scheme = uri.scheme.orEmpty()
            if (scheme != "http" && scheme != "https") return true
            if (AgeUrls.isAgeHost(uri.host.orEmpty())) return false
            openInBrowser(context, uri.toString())
            return true
        }

        override fun onPageStarted(view: WebView?, url: String?, favicon: android.graphics.Bitmap?) {
            if (url != null) viewModel.onPageChanged(url, true)
        }

        override fun onPageFinished(view: WebView?, url: String?) {
            if (url != null) viewModel.onPageChanged(url, false)
        }

        override fun doUpdateVisitedHistory(view: WebView?, url: String?, isReload: Boolean) {
            if (url != null) viewModel.onPageChanged(url, false)
        }

        override fun onReceivedError(
            view: WebView?,
            request: WebResourceRequest?,
            error: WebResourceError?,
        ) {
            if (request?.isForMainFrame == true) {
                val code = error?.errorCode
                val desc = error?.description?.toString()?.takeIf { it.isNotBlank() }
                viewModel.onLoadError(desc ?: "网络错误（$code）")
            }
        }

        override fun onReceivedHttpError(
            view: WebView?,
            request: WebResourceRequest?,
            errorResponse: WebResourceResponse?,
        ) {
            if (request?.isForMainFrame == true) {
                val status = errorResponse?.statusCode ?: 0
                if (status >= 400) viewModel.onLoadError("AGE 返回 HTTP $status")
            }
        }
    }

    val bridgeSupported = WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER)
    val scriptSupported = WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
    if (!bridgeSupported || !scriptSupported) {
        viewModel.onBridgeUnsupported()
        return webView
    }
    runCatching {
        WebViewCompat.addWebMessageListener(
            webView,
            "AniDeskBridge",
            setOf("*"),
            object : WebViewCompat.WebMessageListener {
                override fun onPostMessage(
                    view: WebView,
                    message: WebMessageCompat,
                    sourceOrigin: Uri,
                    isMainFrame: Boolean,
                    replyProxy: JavaScriptReplyProxy,
                ) {
                    val data = message.data ?: return
                    viewModel.onBridgeMessage(data, replyProxy)
                }
            },
        )
        val script = context.assets.open("player_watch_android.js").bufferedReader().use { it.readText() }
        WebViewCompat.addDocumentStartJavaScript(webView, script, setOf("*"))
    }.onFailure {
        viewModel.onBridgeUnsupported()
    }
    return webView
}