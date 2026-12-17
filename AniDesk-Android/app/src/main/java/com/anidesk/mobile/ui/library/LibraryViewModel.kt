package com.anidesk.mobile.ui.library

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.anidesk.mobile.AniDeskApplication
import com.anidesk.mobile.data.ApiResult
import com.anidesk.mobile.data.BacklogItem
import com.anidesk.mobile.data.BacklogUpsert
import com.anidesk.mobile.data.CatalogItem
import com.anidesk.mobile.data.FollowItem
import com.anidesk.mobile.data.FollowUpsert
import com.anidesk.mobile.data.ProgressItem
import com.anidesk.mobile.data.ProgressUpdate
import com.anidesk.mobile.data.ServerConfig
import com.anidesk.mobile.data.StateSnapshot
import com.anidesk.mobile.data.WriteResponse
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

data class LibraryUiState(
    val configLoaded: Boolean = false,
    val configured: Boolean = false,
    val serverUrl: String = "",
    val loading: Boolean = false,
    val refreshing: Boolean = false,
    val follows: List<FollowItem> = emptyList(),
    val backlog: List<BacklogItem> = emptyList(),
    val progress: Map<String, ProgressItem> = emptyMap(),
    val rev: Int? = null,
    val lastUpdatedMillis: Long? = null,
    val error: String? = null,
    val writing: Boolean = false,
    val writeError: String? = null,
    val notice: String? = null,
    val noticeIsError: Boolean = false,
)

class LibraryViewModel(application: Application) : AndroidViewModel(application) {
    private val container = (application as AniDeskApplication).container
    private val settings = container.settingsRepository
    private val snapshots = container.snapshotStore
    private val api = container.apiClient

    private val _state = MutableStateFlow(LibraryUiState())
    val state: StateFlow<LibraryUiState> = _state.asStateFlow()

    private var config = ServerConfig()
    private var noticeJob: Job? = null

    init {
        viewModelScope.launch {
            settings.config.distinctUntilChanged().collect { newConfig ->
                val changedServer = newConfig.normalizedUrl != config.normalizedUrl
                val changedToken = newConfig.token != config.token
                config = newConfig
                container.updateToken(newConfig.token)
                if (changedServer) {
                    loadSnapshot(newConfig)
                }
                _state.update {
                    it.copy(
                        configLoaded = true,
                        configured = newConfig.configured,
                        serverUrl = newConfig.normalizedUrl,
                    )
                }
                if (newConfig.configured) {
                    if (changedToken && !changedServer) {
                        // 令牌刚改正：清掉旧的鉴权错误提示，重新拉取
                        _state.update { it.copy(error = null, writeError = null) }
                    }
                    refresh(force = false)
                } else {
                    _state.update {
                        it.copy(
                            follows = emptyList(),
                            backlog = emptyList(),
                            progress = emptyMap(),
                            rev = null,
                            lastUpdatedMillis = null,
                            error = null,
                            loading = false,
                            refreshing = false,
                        )
                    }
                }
            }
        }
    }

    private fun loadSnapshot(config: ServerConfig) {
        val snapshot = snapshots.read()
        if (snapshot != null && snapshot.serverUrl == config.normalizedUrl) {
            _state.update {
                it.copy(
                    follows = snapshot.follows,
                    backlog = snapshot.backlog,
                    progress = snapshot.progress.associateBy { p -> p.animeId },
                    rev = snapshot.rev,
                    lastUpdatedMillis = snapshot.savedAtMillis.takeIf { t -> t > 0 },
                    error = null,
                )
            }
        } else {
            _state.update {
                it.copy(
                    follows = emptyList(),
                    backlog = emptyList(),
                    progress = emptyMap(),
                    rev = null,
                    lastUpdatedMillis = null,
                    error = null,
                )
            }
        }
    }

    fun refresh(force: Boolean = false) {
        val current = config
        if (!current.configured) return
        val snapshotState = _state.value
        if (snapshotState.loading || snapshotState.refreshing) return
        viewModelScope.launch {
            val hasContent = snapshotState.rev != null
            _state.update {
                it.copy(
                    loading = !hasContent,
                    refreshing = hasContent || force,
                    error = null,
                )
            }
            val since = if (force) null else _state.value.rev
            when (val result = api.getState(current.normalizedUrl, current.token, since)) {
                is ApiResult.Success -> {
                    val response = result.value
                    val now = System.currentTimeMillis()
                    if (response.changed) {
                        val snapshot = StateSnapshot(
                            rev = response.rev,
                            serverUrl = current.normalizedUrl,
                            savedAtMillis = now,
                            follows = response.follows,
                            backlog = response.backlog,
                            progress = response.progress,
                        )
                        snapshots.write(snapshot)
                        _state.update {
                            it.copy(
                                loading = false,
                                refreshing = false,
                                follows = response.follows,
                                backlog = response.backlog,
                                progress = response.progress.associateBy { p -> p.animeId },
                                rev = response.rev,
                                lastUpdatedMillis = now,
                                error = null,
                            )
                        }
                    } else {
                        _state.update {
                            it.copy(
                                loading = false,
                                refreshing = false,
                                rev = response.rev,
                                error = null,
                            )
                        }
                    }
                }
                is ApiResult.Failure -> {
                    _state.update {
                        it.copy(
                            loading = false,
                            refreshing = false,
                            error = result.message,
                        )
                    }
                }
            }
        }
    }

    fun updateProgress(animeId: String, update: ProgressUpdate, onSuccess: () -> Unit) {
        performWrite(
            successText = "已更新观看进度",
            onSuccess = onSuccess,
            call = { api.updateProgress(config.normalizedUrl, config.token, animeId, update) },
        )
    }

    fun updateBacklogWatched(animeId: String, watchedEpisode: Int, onSuccess: () -> Unit) {
        performWrite(
            successText = "已更新已看集数",
            onSuccess = onSuccess,
            call = { api.updateBacklogWatched(config.normalizedUrl, config.token, animeId, watchedEpisode) },
        )
    }

    fun removeFollow(animeId: String, onSuccess: () -> Unit) {
        performWrite(
            successText = "已取消追番",
            onSuccess = onSuccess,
            call = { api.removeFollow(config.normalizedUrl, config.token, animeId) },
        )
    }

    fun removeBacklog(animeId: String, onSuccess: () -> Unit) {
        performWrite(
            successText = "已移出补番",
            onSuccess = onSuccess,
            call = { api.removeBacklog(config.normalizedUrl, config.token, animeId) },
        )
    }

    fun addFollow(item: CatalogItem, onSuccess: () -> Unit) {
        performWrite(
            successText = "已加入追番",
            onSuccess = onSuccess,
            call = {
                api.addFollow(
                    baseUrl = config.normalizedUrl,
                    token = config.token,
                    animeId = item.animeId,
                    body = FollowUpsert(
                        titleCn = item.titleCn,
                        titleNative = item.titleNative,
                        coverUrl = item.coverUrl,
                        bgmId = item.bgmId.takeIf { it > 0 }?.toLong(),
                        seasonYear = item.seasonYear,
                        season = item.season,
                    ),
                )
            },
        )
    }

    fun addBacklog(item: CatalogItem, onSuccess: () -> Unit) {
        performWrite(
            successText = "已加入补番",
            onSuccess = onSuccess,
            call = {
                api.addBacklog(
                    baseUrl = config.normalizedUrl,
                    token = config.token,
                    animeId = item.animeId,
                    body = BacklogUpsert(
                        titleCn = item.titleCn,
                        titleNative = item.titleNative,
                        coverUrl = item.coverUrl,
                        bgmId = item.bgmId.takeIf { it > 0 }?.toLong(),
                        watchedEpisode = 0,
                    ),
                )
            },
        )
    }

    fun clearWriteError() {
        _state.update { it.copy(writeError = null) }
    }

    private fun performWrite(
        successText: String,
        onSuccess: () -> Unit,
        call: suspend () -> ApiResult<WriteResponse>,
    ) {
        if (_state.value.writing) return
        if (!config.configured) {
            _state.update { it.copy(writeError = "还没有配置服务器") }
            return
        }
        viewModelScope.launch {
            _state.update { it.copy(writing = true, writeError = null) }
            when (val result = call()) {
                is ApiResult.Success -> {
                    _state.update { it.copy(writing = false, writeError = null) }
                    onSuccess()
                    showNotice(successText, false)
                    // 写入成功后服务端 rev 已增加，条件拉取会返回最新全量状态
                    refresh(force = false)
                }
                is ApiResult.Failure -> {
                    _state.update { it.copy(writing = false, writeError = result.message) }
                }
            }
        }
    }

    private fun showNotice(text: String, isError: Boolean) {
        noticeJob?.cancel()
        _state.update { it.copy(notice = text, noticeIsError = isError) }
        noticeJob = viewModelScope.launch {
            delay(3000)
            _state.update { if (it.notice == text) it.copy(notice = null) else it }
        }
    }
}