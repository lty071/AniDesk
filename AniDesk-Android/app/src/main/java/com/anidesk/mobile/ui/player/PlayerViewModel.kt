package com.anidesk.mobile.ui.player

import android.app.Application
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import androidx.webkit.JavaScriptReplyProxy
import com.anidesk.mobile.AniDeskApplication
import com.anidesk.mobile.data.AgeDetail
import com.anidesk.mobile.data.AgeDetailResult
import com.anidesk.mobile.data.AgeLine
import com.anidesk.mobile.data.AgeUrls
import com.anidesk.mobile.data.ApiResult
import com.anidesk.mobile.data.AutoMatchOutcome
import com.anidesk.mobile.data.LocalWatch
import com.anidesk.mobile.data.ProgressUpdate
import com.anidesk.mobile.data.ServerConfig
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import java.util.Locale
import kotlin.math.abs

@Serializable
data class BridgeSample(
    val kind: String = "",
    val key: String = "",
    val duration: Double? = null,
    val position: Double? = null,
    val covered: Double = 0.0,
    val area: Double = 0.0,
    val buffered: Double = 0.0,
    val paused: Boolean = true,
    val ended: Boolean = false,
    val frameReady: Boolean = false,
    val waiting: Boolean = false,
    val waitingMs: Double = 0.0,
    val waitMs: Double = 0.0,
    val waits: Int = 0,
    val width: Int = 0,
    val height: Int = 0,
    val dropped: Int = 0,
    val frames: Int = 0,
    val error: Int = 0,
    val seeking: Boolean = false,
    val volume: Double = 1.0,
    val muted: Boolean = false,
)

data class PlayerUiState(
    val started: Boolean = false,
    val title: String = "",
    val linking: Boolean = false,
    val matching: Boolean = false,
    val detailLoading: Boolean = false,
    val detailError: String? = null,
    val detail: AgeDetail? = null,
    val error: String? = null,
    val fallbackOpenUrl: String? = null,
    val pageUrl: String? = null,
    val shellIframeUrl: String? = null,
    val switchingEpisode: Boolean = false,
    val loadNonce: Int = 0,
    val webLoading: Boolean = false,
    val pageError: String? = null,
    val currentSeries: String? = null,
    val currentLine: Int? = null,
    val currentEpisode: Int = 0,
    val currentUrl: String? = null,
    val hasMedia: Boolean = false,
    val paused: Boolean = true,
    val completed: Boolean = false,
    val position: Double = 0.0,
    val duration: Double = 0.0,
    val buffered: Double = 0.0,
    val muted: Boolean = false,
    val volume: Double = 1.0,
    val waitingNow: Boolean = false,
    val waitingMs: Double = 0.0,
    val waits: Int = 0,
    val waitMs: Double = 0.0,
    val droppedFrames: Int = 0,
    val totalFrames: Int = 0,
    val videoWidth: Int = 0,
    val videoHeight: Int = 0,
    val videoError: Int = 0,
    val seeking: Boolean = false,
    val tapCount: Int = 0,
    val statusText: String = "正在启动播放器…",
    val notice: String? = null,
    val syncWarning: String? = null,
)

class PlayerViewModel(application: Application) : AndroidViewModel(application) {
    private val container = (application as AniDeskApplication).container
    private val settings = container.settingsRepository
    private val api = container.apiClient
    private val store = container.playbackStore
    private val ageClient = container.ageClient
    private val repository = container.playbackRepository
    private val json = Json { ignoreUnknownKeys = true }

    private val _state = MutableStateFlow(PlayerUiState())
    val state: StateFlow<PlayerUiState> = _state.asStateFlow()

    private var request: PlayerRequest? = null
    private var config = ServerConfig()
    private var ageDetail: AgeDetail? = null

    private var currentSeries: String? = null
    private var currentLine: Int? = null
    private var currentEpisode: Int = 0
    private var currentRouteKey: String = ""

    private var watchedEpisode: Int = 0
    private var resumeEpisode: Int = 0
    private var resumePosition: Double = 0.0
    private var targetWanted: Int = 0

    private var resumeTarget: Double = 0.0
    private var resumeAttempts: Int = 0
    private var lastResumeTryAt: Long = 0L
    private var resumeSettled: Boolean = false

    private data class TimedSample(val sample: BridgeSample, val receivedAtElapsed: Long)

    private val samples = mutableMapOf<String, TimedSample>()
    private val proxies = mutableMapOf<String, JavaScriptReplyProxy>()
    private var lastChosenSample: BridgeSample? = null
    private var lastChosenKey: String = ""

    private var lastSaveAt: Long = 0L
    private var lastSavedPos: Double = -1.0
    private var wasPlaying: Boolean = false
    private var completedRouteKey: String? = null
    private var ignoreBridgeUntil: Long = 0L
    private val saveMutex = Mutex()
    private var left: Boolean = false
    private var startCalled: Boolean = false

    fun start(req: PlayerRequest) {
        if (startCalled) return
        startCalled = true
        request = req
        _state.update {
            it.copy(
                started = true,
                title = req.displayTitle,
                linking = true,
                statusText = "正在准备播放…",
                syncWarning = if (!req.inLibrary) "该作品未加入追番/补番，进度只保存在本机" else null,
            )
        }
        viewModelScope.launch {
            config = settings.config.first()
            container.updateToken(config.token)
            computeWatchPlan()
            resolveAndStart()
        }
    }

    private fun computeWatchPlan() {
        val req = request ?: return
        val local = store.watch.value[req.animeId]
        val serverTime = parseIsoMillis(req.lastWatchedAt)
        val useLocal = local != null && local.updatedAt >= serverTime
        val latestEpisode = if (useLocal) local!!.episode else req.lastWatchedEpisode
        val latestPosition = if (useLocal) local!!.positionSeconds else req.lastPositionSeconds
        val latestCompleted = if (useLocal) local!!.completed else req.lastWatchCompleted
        watchedEpisode = maxOf(
            req.watchedEpisode,
            req.backlogWatchedEpisode,
            if (req.lastWatchCompleted) req.lastWatchedEpisode else 0,
            local?.takeIf { it.completed }?.episode ?: 0,
        )
        resumeEpisode = if (!latestCompleted && latestEpisode > 0) latestEpisode else 0
        resumePosition = if (!latestCompleted && latestEpisode > 0 && latestPosition >= 4.0) {
            latestPosition
        } else {
            0.0
        }
        targetWanted = when {
            resumeEpisode > watchedEpisode -> resumeEpisode
            watchedEpisode > 0 -> watchedEpisode + 1
            else -> 0
        }
    }

    private suspend fun resolveAndStart(
        preferredLinkId: String? = request?.preferredLinkId,
        startEpisode: Int = 0,
        allowAutoMatch: Boolean = true,
    ) {
        val req = request ?: return
        _state.update {
            it.copy(
                linking = true,
                error = null,
                fallbackOpenUrl = null,
                notice = null,
                pageError = null,
                statusText = "正在准备播放…",
            )
        }
        var links = store.linksFor(req.animeId)

        if (links.isEmpty() && allowAutoMatch) {
            _state.update { it.copy(matching = true, statusText = "正在查找 AGE 片源…") }
            val outcome = repository.autoMatchAndSave(
                req.animeId,
                req.titleCn,
                req.titleNative,
                req.seasonYear,
                req.startDate,
            )
            _state.update { it.copy(matching = false) }
            when (outcome) {
                is AutoMatchOutcome.Failed -> {
                    _state.update {
                        it.copy(
                            linking = false,
                            error = outcome.message,
                            statusText = "片源匹配失败",
                        )
                    }
                    return
                }
                is AutoMatchOutcome.Saved -> {
                    links = store.linksFor(req.animeId)
                }
            }
        }

        val sorted = links.sortedBy { it.sortOrder }
        val preferred = preferredLinkId?.let { id -> sorted.firstOrNull { it.id == id } }
        val ageLink = when {
            preferred != null && AgeUrls.seriesId(preferred.url) != null -> preferred
            else -> sorted.firstOrNull { it.isDefault && AgeUrls.seriesId(it.url) != null }
                ?: sorted.firstOrNull { AgeUrls.seriesId(it.url) != null }
        }
        val displayLink = preferred ?: sorted.firstOrNull { it.isDefault } ?: sorted.firstOrNull()
        if (ageLink == null) {
            val openUrl = displayLink?.url
            _state.update {
                it.copy(
                    linking = false,
                    error = if (displayLink == null) "尚未添加播放地址" else "当前播放地址不是 agedm.io 链接，无法内置播放，可用浏览器打开",
                    fallbackOpenUrl = openUrl,
                    statusText = "无法内置播放",
                )
            }
            return
        }

        val series = AgeUrls.seriesId(ageLink.url) ?: return
        val linkRoute = AgeUrls.parsePlay(ageLink.url)
        currentSeries = series
        _state.update {
            it.copy(
                linking = true,
                detailLoading = true,
                detailError = null,
                statusText = "正在读取 AGE 剧集列表…",
            )
        }
        when (val detailResult = ageClient.fetchDetail(series)) {
            is AgeDetailResult.Failure -> {
                val detailUrl = AgeUrls.detailUrl(series)
                currentLine = linkRoute?.line
                currentEpisode = 0
                resetBridgeState()
                _state.update {
                    it.copy(
                        linking = false,
                        switchingEpisode = false,
                        detailLoading = false,
                        detailError = detailResult.message,
                        currentSeries = series,
                        currentLine = linkRoute?.line,
                        currentEpisode = 0,
                        pageUrl = detailUrl,
                        shellIframeUrl = null,
                        currentUrl = detailUrl,
                        loadNonce = it.loadNonce + 1,
                        webLoading = true,
                        notice = "读取 AGE 剧集列表失败：${detailResult.message}，已打开 AGE 作品页",
                        statusText = "已打开 AGE 作品页",
                        hasMedia = false,
                        completed = false,
                    )
                }
                return
            }
            is AgeDetailResult.Success -> {
                val detail = detailResult.detail
                ageDetail = detail
                _state.update { it.copy(detail = detail, detailLoading = false, detailError = null) }
                startFromDetail(detail, series, linkRoute?.line, if (startEpisode > 0) startEpisode else targetWanted)
            }
        }
    }

    private suspend fun startFromDetail(detail: AgeDetail, series: String, preferredLine: Int?, wanted: Int) {
        val linesWithEpisodes = detail.lines.filter { it.episodes.isNotEmpty() }
        if (linesWithEpisodes.isEmpty()) {
            val detailUrl = AgeUrls.detailUrl(series)
            currentLine = preferredLine
            currentEpisode = 0
            resetBridgeState()
            val msg = "AGE 暂未提供可播放的剧集"
            _state.update {
                it.copy(
                    linking = false,
                    switchingEpisode = false,
                    currentSeries = series,
                    currentLine = preferredLine,
                    currentEpisode = 0,
                    pageUrl = detailUrl,
                    shellIframeUrl = null,
                    currentUrl = detailUrl,
                    loadNonce = it.loadNonce + 1,
                    webLoading = true,
                    notice = msg,
                    statusText = msg,
                    hasMedia = false,
                    completed = false,
                )
            }
            return
        }

        val chosen: Triple<AgeLine, Int, String>? = if (wanted > 0) {
            val line = detail.lineFor(wanted, preferredLine)
                ?: detail.lineFor(wanted)
            line?.let { foundLine ->
                foundLine.episodes.firstOrNull { it.episode == wanted }?.let { ep ->
                    Triple(foundLine, ep.episode, AgeUrls.playUrl(series, foundLine.line, ep.episode))
                }
            }
        } else {
            val line = preferredLine?.let { ln ->
                linesWithEpisodes.firstOrNull { it.line == ln }
            } ?: linesWithEpisodes.first()
            line.episodes.minByOrNull { it.episode }?.let { ep ->
                Triple(line, ep.episode, AgeUrls.playUrl(series, line.line, ep.episode))
            }
        }

        if (chosen == null) {
            val detailUrl = AgeUrls.detailUrl(series)
            currentLine = preferredLine
            currentEpisode = 0
            resetBridgeState()
            val msg = if (wanted > 0) {
                "AGE 暂未列出第 $wanted 集，可以在原网页查看可用集数"
            } else {
                "AGE 暂未提供可播放的剧集"
            }
            _state.update {
                it.copy(
                    linking = false,
                    switchingEpisode = false,
                    currentSeries = series,
                    currentLine = preferredLine,
                    currentEpisode = 0,
                    pageUrl = detailUrl,
                    shellIframeUrl = null,
                    currentUrl = detailUrl,
                    loadNonce = it.loadNonce + 1,
                    webLoading = true,
                    notice = msg,
                    statusText = msg,
                    hasMedia = false,
                    completed = false,
                )
            }
            return
        }

        val (line, episode, url) = chosen
        resetBridgeState()
        currentSeries = series
        currentLine = line.line
        currentEpisode = episode
        currentRouteKey = AgeUrls.canonicalPlayUrl(url).orEmpty()
        resumeTarget = if (resumeEpisode == episode && resumePosition >= 4.0) resumePosition else 0.0
        resumeAttempts = 0
        lastResumeTryAt = 0L
        resumeSettled = resumeTarget <= 0.0
        val status = if (resumeTarget > 0) {
            "正在准备第 $episode 集并定位到 ${formatClock(resumeTarget)}…"
        } else {
            "正在准备第 $episode 集…"
        }
        _state.update {
            it.copy(
                linking = true,
                switchingEpisode = true,
                error = null,
                currentSeries = series,
                currentLine = line.line,
                currentEpisode = episode,
                pageUrl = null,
                shellIframeUrl = null,
                currentUrl = url,
                pageError = null,
                hasMedia = false,
                paused = true,
                completed = false,
                statusText = status,
                notice = null,
            )
        }
        loadEpisodePage(series, line.line, episode, url)
    }

    /**
     * 先用 OkHttp 读取 AGE 播放页，提取云解析 iframe 地址，再交给本地轻量壳页面播放。
     * 这样 WebView 不再加载 AGE 整页的广告、图片和脚本；提取失败时退回加载原播放页。
     */
    private suspend fun loadEpisodePage(series: String, line: Int, episode: Int, playUrl: String) {
        val canonical = AgeUrls.canonicalPlayUrl(playUrl) ?: playUrl
        currentSeries = series
        currentLine = line
        currentEpisode = episode
        currentRouteKey = canonical
        val result = ageClient.fetchPlayIframe(canonical)
        ignoreBridgeUntil = SystemClock.elapsedRealtime() + 800L
        when (result) {
            is com.anidesk.mobile.data.AgePlayResult.Success -> {
                _state.update {
                    it.copy(
                        linking = false,
                        switchingEpisode = false,
                        error = null,
                        currentSeries = series,
                        currentLine = line,
                        currentEpisode = episode,
                        pageUrl = canonical,
                        shellIframeUrl = result.iframeUrl,
                        currentUrl = canonical,
                        loadNonce = it.loadNonce + 1,
                        webLoading = false,
                        pageError = null,
                        hasMedia = false,
                        paused = true,
                        completed = false,
                        statusText = if (resumeTarget > 0.0) {
                            "正在载入并定位到 ${formatClock(resumeTarget)}…"
                        } else {
                            "正在载入第 $episode 集…"
                        },
                        notice = null,
                    )
                }
            }
            is com.anidesk.mobile.data.AgePlayResult.Failure -> {
                _state.update {
                    it.copy(
                        linking = false,
                        switchingEpisode = false,
                        error = null,
                        currentSeries = series,
                        currentLine = line,
                        currentEpisode = episode,
                        pageUrl = canonical,
                        shellIframeUrl = null,
                        currentUrl = canonical,
                        loadNonce = it.loadNonce + 1,
                        webLoading = true,
                        pageError = null,
                        hasMedia = false,
                        paused = true,
                        completed = false,
                        statusText = "正在打开原播放页…",
                        notice = "未能提取播放器地址（${result.message}），已打开原网页",
                    )
                }
            }
        }
    }

    private fun currentProxy(): JavaScriptReplyProxy? {
        val key = lastChosenKey.ifEmpty { proxies.keys.lastOrNull().orEmpty() }
        return proxies[key] ?: proxies.values.lastOrNull()
    }

    private fun sendBridgeCommand(payload: String) {
        runCatching { currentProxy()?.postMessage(payload) }
    }

    private fun pauseCurrentPlayback() {
        sendBridgeCommand("{\"cmd\":\"pause\"}")
    }

    private fun switchToEpisode(series: String, line: Int, episode: Int, playUrl: String) {
        saveCurrentIfNeeded()
        pauseCurrentPlayback()
        resetBridgeState()
        val canonical = AgeUrls.canonicalPlayUrl(playUrl) ?: playUrl
        currentSeries = series
        currentLine = line
        currentEpisode = episode
        currentRouteKey = canonical
        resumeTarget = if (resumeEpisode == episode && resumePosition >= 4.0) resumePosition else 0.0
        resumeAttempts = 0
        lastResumeTryAt = 0L
        resumeSettled = resumeTarget <= 0.0
        _state.update {
            it.copy(
                switchingEpisode = true,
                currentSeries = series,
                currentLine = line,
                currentEpisode = episode,
                currentUrl = canonical,
                pageError = null,
                hasMedia = false,
                paused = true,
                completed = false,
                statusText = "正在准备第 $episode 集…",
                notice = null,
            )
        }
        viewModelScope.launch {
            loadEpisodePage(series, line, episode, canonical)
        }
    }

    private fun resetBridgeState() {
        samples.clear()
        proxies.clear()
        lastChosenSample = null
        lastChosenKey = ""
        wasPlaying = false
        lastSaveAt = 0L
        lastSavedPos = -1.0
        _state.update {
            it.copy(
                position = 0.0,
                duration = 0.0,
                buffered = 0.0,
                muted = false,
                volume = 1.0,
                waitingNow = false,
                waitingMs = 0.0,
                waits = 0,
                waitMs = 0.0,
                droppedFrames = 0,
                totalFrames = 0,
                videoWidth = 0,
                videoHeight = 0,
                videoError = 0,
                seeking = false,
            )
        }
    }

    /** 页面切换（仅顶层 WebView 回调）。 */
    fun onPageChanged(url: String, loading: Boolean) {
        if (_state.value.switchingEpisode) return
        if (!url.startsWith("http", ignoreCase = true)) return
        val route = AgeUrls.parsePlay(url)
        if (route != null) {
            if (route.episode != currentEpisode || route.line != currentLine || route.seriesId != currentSeries) {
                // 站点内自行跳转到了另一集：先保存旧集进度，再重置本集状态
                if (currentEpisode > 0 && currentEpisode != route.episode) saveCurrentIfNeeded()
                currentSeries = route.seriesId
                currentLine = route.line
                currentEpisode = route.episode
                resetBridgeState()
                resumeTarget = if (resumeEpisode == route.episode && resumePosition >= 4.0) resumePosition else 0.0
                resumeAttempts = 0
                lastResumeTryAt = 0L
                resumeSettled = resumeTarget <= 0.0
            }
            currentRouteKey = route.canonicalUrl
            _state.update {
                it.copy(
                    currentUrl = url,
                    currentSeries = route.seriesId,
                    currentLine = route.line,
                    currentEpisode = route.episode,
                    webLoading = loading,
                    pageError = if (loading) null else it.pageError,
                    completed = if (route.canonicalUrl == completedRouteKey) true else it.completed,
                )
            }
            if (!loading) {
                _state.update {
                    it.copy(
                        statusText = if (it.hasMedia) {
                            it.statusText
                        } else {
                            "页面已载入 · 正在等待视频画面"
                        },
                    )
                }
            }
        } else {
            val seriesId = AgeUrls.seriesId(url)
            _state.update {
                it.copy(
                    currentUrl = url,
                    webLoading = loading,
                    pageError = if (loading) null else it.pageError,
                    currentEpisode = if (seriesId != null && !url.contains("/play/")) 0 else it.currentEpisode,
                )
            }
        }
    }

    fun onLoadError(message: String) {
        _state.update {
            it.copy(
                webLoading = false,
                pageError = message,
                statusText = "播放页载入失败",
            )
        }
    }

    fun onBridgeUnsupported() {
        _state.update {
            it.copy(syncWarning = "系统 WebView 版本较旧，无法自动记录播放进度，可继续在页面内观看")
        }
    }

    /** 来自注入脚本（任意 frame）的样本。 */
    fun onBridgeMessage(raw: String, replyProxy: JavaScriptReplyProxy) {
        if (_state.value.switchingEpisode) return
        val sample = runCatching { json.decodeFromString<BridgeSample>(raw) }.getOrNull() ?: return
        if (sample.kind == "tap") {
            _state.update { it.copy(tapCount = it.tapCount + 1) }
            return
        }
        val nowElapsed = SystemClock.elapsedRealtime()
        if (nowElapsed < ignoreBridgeUntil) return
        if (sample.kind == "videoError") {
            val code = sample.error.coerceAtLeast(1)
            _state.update {
                it.copy(
                    videoError = code,
                    waitingNow = false,
                    paused = true,
                    statusText = "视频播放出错（$code）",
                )
            }
            return
        }
        if (sample.kind != "sample" || sample.key.isBlank()) return
        val duration = sample.duration ?: return
        val position = sample.position ?: return
        if (!duration.isFinite() || duration < 120.0 || duration > 86400.0) return
        if (!position.isFinite() || position < 0.0) return

        samples[sample.key] = TimedSample(sample, nowElapsed)
        proxies[sample.key] = replyProxy
        val iterator = samples.entries.iterator()
        while (iterator.hasNext()) {
            val entry = iterator.next()
            if (nowElapsed - entry.value.receivedAtElapsed > 3000) {
                proxies.remove(entry.key)
                iterator.remove()
            }
        }
        val chosen = chooseSample(nowElapsed) ?: return
        val selected = chosen.sample
        lastChosenSample = selected
        lastChosenKey = selected.key
        val selectedPos = selected.position ?: return
        val selectedDur = selected.duration ?: return
        val complete = selected.ended && selectedDur >= 120.0 && selected.covered >= selectedDur * 0.8
        val episode = currentEpisode
        val routeKey = currentRouteKey

        if (!complete) handleResumeSeek(chosen, nowElapsed)

        _state.update {
            it.copy(
                hasMedia = true,
                paused = selected.paused || complete,
                completed = if (complete) true else it.completed,
                position = selectedPos.coerceIn(0.0, selectedDur.coerceAtLeast(0.0)),
                duration = selectedDur,
                buffered = selected.buffered.coerceIn(0.0, selectedDur.coerceAtLeast(0.0)),
                muted = selected.muted,
                volume = selected.volume.coerceIn(0.0, 1.0),
                waitingNow = selected.waiting && !selected.paused && !complete,
                waitingMs = selected.waitingMs.coerceAtLeast(0.0),
                waits = selected.waits.coerceAtLeast(0),
                waitMs = selected.waitMs.coerceAtLeast(0.0),
                droppedFrames = selected.dropped.coerceAtLeast(0),
                totalFrames = selected.frames.coerceAtLeast(0),
                videoWidth = selected.width.coerceAtLeast(0),
                videoHeight = selected.height.coerceAtLeast(0),
                videoError = selected.error.coerceAtLeast(0),
                seeking = selected.seeking,
            )
        }

        if (complete) {
            if (episode > 0 && completedRouteKey != routeKey) {
                completedRouteKey = routeKey
                saveProgress(episode, selectedPos, completed = true)
            }
            _state.update {
                it.copy(
                    paused = true,
                    completed = true,
                    statusText = "已标记看完",
                )
            }
            return
        }

        if (episode <= 0) return

        if (resumeTarget > 0.0 && !resumeSettled) {
            _state.update {
                it.copy(statusText = "正在定位到 ${formatClock(resumeTarget)}…")
            }
            return
        }

        val playing = !selected.paused
        val sinceSave = if (lastSaveAt == 0L) 0L else nowElapsed - lastSaveAt
        if (selected.error > 0) {
            _state.update { it.copy(statusText = "视频播放出错（${selected.error}）") }
        } else if (playing && selected.waiting) {
            _state.update {
                it.copy(
                    statusText = if (selected.waitingMs >= 6000.0) "播放不畅 · 可换线或重试" else "正在缓冲…",
                )
            }
        } else if (wasPlaying && selected.paused) {
            if (selectedPos >= 1.0 && abs(selectedPos - lastSavedPos) >= 0.5) {
                saveProgress(episode, selectedPos, completed = false)
            }
            _state.update { it.copy(statusText = "已暂停 · ${formatClock(selectedPos)}") }
        } else if (sinceSave >= 8000 && abs(selectedPos - lastSavedPos) >= 0.75 && selectedPos <= 86400.0) {
            saveProgress(episode, selectedPos, completed = false)
            _state.update {
                it.copy(statusText = "播放中 ${formatClock(selectedPos)} · 已记录至 ${formatClock(selectedPos)}")
            }
        } else if (playing) {
            val suffix = if (config.configured && request?.inLibrary == true) "自动保存进度" else "仅本机进度"
            _state.update {
                it.copy(statusText = "播放中 ${formatClock(selectedPos)} · $suffix")
            }
        } else if (!wasPlaying && lastSavedPos < 0.0) {
            _state.update {
                it.copy(
                    statusText = if (selectedPos < 1.0) {
                        "请点击视频画面开始播放"
                    } else {
                        "已就绪 · ${formatClock(selectedPos)}"
                    }
                )
            }
        }
        wasPlaying = playing
    }

    private fun chooseSample(nowElapsed: Long): TimedSample? {
        return samples.values
            .asSequence()
            .filter { nowElapsed - it.receivedAtElapsed <= 3000 }
            .sortedWith(
                compareByDescending<TimedSample> { !it.sample.paused || it.sample.covered >= 1.0 }
                    .thenByDescending { it.sample.area }
                    .thenByDescending { it.sample.covered }
            )
            .firstOrNull()
    }

    private fun handleResumeSeek(chosen: TimedSample, nowElapsed: Long) {
        if (resumeTarget <= 0.0 || resumeSettled) return
        val sample = chosen.sample
        val pos = sample.position ?: 0.0
        val dur = sample.duration ?: return
        if (pos >= resumeTarget - 5.0 && pos <= resumeTarget + 60.0) {
            resumeSettled = true
            return
        }
        if (pos > resumeTarget + 60.0) {
            resumeSettled = true
            return
        }
        if (dur <= resumeTarget + 2.0) {
            resumeSettled = true
            return
        }
        if (resumeAttempts >= 8) {
            resumeSettled = true
            return
        }
        if (nowElapsed - lastResumeTryAt < 1000) return
        val proxy = proxies[chosen.sample.key] ?: return
        lastResumeTryAt = nowElapsed
        resumeAttempts++
        runCatching {
            proxy.postMessage("{\"cmd\":\"seek\",\"seconds\":${resumeTarget}}")
        }
    }

    fun navigateToEpisode(episode: Int, line: Int? = null) {
        if (_state.value.switchingEpisode) return
        val detail = ageDetail ?: return
        val series = currentSeries ?: return
        if (episode !in 1..100000) return
        val chosenLine = line?.let { ln ->
            detail.lines.firstOrNull { it.line == ln && it.episodes.any { it.episode == episode } }
        } ?: currentLine?.let { detail.lineFor(episode, it) } ?: detail.lineFor(episode)
        if (chosenLine == null) {
            _state.update { it.copy(notice = "AGE 当前线路没有第 $episode 集") }
            return
        }
        val url = AgeUrls.playUrl(series, chosenLine.line, episode)
        if (currentEpisode == episode && currentLine == chosenLine.line &&
            AgeUrls.canonicalPlayUrl(_state.value.currentUrl.orEmpty()) == url
        ) {
            return
        }
        switchToEpisode(series, chosenLine.line, episode, url)
    }

    fun togglePlayPause() {
        val s = _state.value
        if (!s.hasMedia || s.switchingEpisode) return
        val play = s.paused
        resumeSettled = true
        _state.update {
            it.copy(
                paused = !play,
                completed = if (play) false else it.completed,
                seeking = false,
            )
        }
        sendBridgeCommand(if (play) "{\"cmd\":\"play\"}" else "{\"cmd\":\"pause\"}")
    }

    fun seekTo(seconds: Double) {
        val s = _state.value
        if (!s.hasMedia || s.duration <= 0.0 || s.switchingEpisode) return
        if (!seconds.isFinite()) return
        val target = seconds.coerceIn(0.0, maxOf(0.0, s.duration - 1.0))
        resumeSettled = true
        _state.update { it.copy(position = target, seeking = true, completed = false) }
        sendBridgeCommand("{\"cmd\":\"seek\",\"seconds\":${String.format(Locale.US, "%.3f", target)}}")
    }

    fun seekBy(deltaSeconds: Double) {
        seekTo(_state.value.position + deltaSeconds)
    }

    fun toggleMute() {
        val s = _state.value
        if (!s.hasMedia) return
        _state.update { it.copy(muted = !it.muted) }
        sendBridgeCommand("{\"cmd\":\"mute\"}")
    }

    fun reloadPage() {
        val s = _state.value
        if (s.pageUrl == null || s.switchingEpisode) return
        val series = currentSeries
        val line = currentLine
        val episode = currentEpisode
        if (series != null && line != null && episode > 0) {
            val playUrl = currentRouteKey.ifEmpty { AgeUrls.playUrl(series, line, episode) }
            val currentPos = lastChosenSample?.position?.takeIf { it >= 4.0 } ?: resumeTarget
            saveCurrentIfNeeded()
            pauseCurrentPlayback()
            resetBridgeState()
            resumeTarget = currentPos
            resumeAttempts = 0
            lastResumeTryAt = 0L
            resumeSettled = resumeTarget <= 0.0
            _state.update {
                it.copy(
                    switchingEpisode = true,
                    pageError = null,
                    hasMedia = false,
                    paused = true,
                    statusText = "正在重新载入第 $episode 集…",
                    notice = null,
                )
            }
            viewModelScope.launch { loadEpisodePage(series, line, episode, playUrl) }
            return
        }
        pauseCurrentPlayback()
        resetBridgeState()
        resumeAttempts = 0
        lastResumeTryAt = 0L
        resumeSettled = resumeTarget <= 0.0
        _state.update {
            it.copy(
                pageError = null,
                shellIframeUrl = null,
                webLoading = true,
                loadNonce = it.loadNonce + 1,
                hasMedia = false,
                paused = true,
                statusText = "正在重新载入…",
                notice = null,
            )
        }
    }

    fun retryStart() {
        if (_state.value.linking) return
        viewModelScope.launch { resolveAndStart() }
    }

    fun addManualLinkAndRetry(name: String, url: String): String? {
        val req = request ?: return "播放器尚未准备好"
        if (!com.anidesk.mobile.data.PlaybackStore.isValidHttpUrl(url)) {
            return "请输入 http:// 或 https:// 开头的有效地址"
        }
        val link = store.addLink(req.animeId, name, url)
        viewModelScope.launch {
            resolveAndStart(preferredLinkId = link.id, startEpisode = 0, allowAutoMatch = false)
        }
        return null
    }

    private fun saveCurrentIfNeeded() {
        val sample = lastChosenSample ?: return
        val episode = currentEpisode
        if (episode <= 0 || currentRouteKey.isEmpty()) return
        if (completedRouteKey == currentRouteKey) return
        if (resumeTarget > 0.0 && !resumeSettled) return
        val pos = sample.position ?: return
        if (!pos.isFinite() || pos < 1.0 || pos > 86400.0) return
        if (abs(pos - lastSavedPos) < 0.5) return
        saveProgress(episode, pos, completed = false)
    }

    private fun saveProgress(episode: Int, position: Double, completed: Boolean) {
        val req = request ?: return
        val cleanPos = if (completed) 0.0 else position.coerceIn(0.0, 86400.0)
        val routeKey = currentRouteKey
        val nowWall = System.currentTimeMillis()
        store.saveWatch(
            req.animeId,
            LocalWatch(
                url = routeKey,
                episode = episode,
                positionSeconds = cleanPos,
                completed = completed,
                updatedAt = nowWall,
            ),
        )
        lastSaveAt = SystemClock.elapsedRealtime()
        lastSavedPos = if (completed) -1.0 else cleanPos
        if (completed) {
            watchedEpisode = maxOf(watchedEpisode, episode)
            completedRouteKey = routeKey
            _state.update { it.copy(completed = true, statusText = "已标记看完") }
        }
        if (!config.configured || !req.inLibrary) return
        val update = ProgressUpdate(
            title = req.displayTitle,
            watchedEpisode = if (completed) watchedEpisode else null,
            lastWatchedEpisode = episode,
            lastPositionSeconds = cleanPos,
            lastWatchCompleted = completed,
        )
        val baseUrl = config.normalizedUrl
        val token = config.token
        val animeId = req.animeId
        container.launchIo {
            saveMutex.withLock {
                when (val result = api.updateProgress(baseUrl, token, animeId, update)) {
                    is ApiResult.Success -> {
                        _state.update {
                            if (it.syncWarning != null && req.inLibrary) it.copy(syncWarning = null) else it
                        }
                    }
                    is ApiResult.Failure -> {
                        val warning = if (result.code == 404) {
                            "该作品不在追番或补番列表中，进度只保存在本机"
                        } else {
                            "进度同步失败：${result.message}"
                        }
                        _state.update { it.copy(syncWarning = warning) }
                    }
                }
            }
        }
    }

    /** 离开播放页时强制保存最后位置（会写入本机，并在配置允许时写服务端）。 */
    fun onLeave() {
        if (left) return
        left = true
        saveCurrentIfNeeded()
        samples.clear()
        proxies.clear()
        lastChosenSample = null
        lastChosenKey = ""
    }

    fun currentOpenUrl(): String? {
        val s = _state.value
        return s.currentUrl ?: s.pageUrl ?: s.currentSeries?.let { AgeUrls.detailUrl(it) }
    }
}