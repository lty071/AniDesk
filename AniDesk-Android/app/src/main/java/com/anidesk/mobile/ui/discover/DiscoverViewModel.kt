package com.anidesk.mobile.ui.discover

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.anidesk.mobile.AniDeskApplication
import com.anidesk.mobile.data.ApiResult
import com.anidesk.mobile.data.CatalogItem
import com.anidesk.mobile.data.ServerConfig
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.util.Calendar

data class DiscoverUiState(
    val configLoaded: Boolean = false,
    val configured: Boolean = false,
    val serverUrl: String = "",
    val year: Int = defaultYear(),
    val season: String = defaultSeason(),
    val activeQuery: String = "",
    val items: List<CatalogItem> = emptyList(),
    val loading: Boolean = false,
    val error: String? = null,
    val stale: Boolean = false,
    val cached: Boolean = false,
    val detail: CatalogItem? = null,
    val detailLoading: Boolean = false,
    val detailError: String? = null,
)

class DiscoverViewModel(application: Application) : AndroidViewModel(application) {
    private val container = (application as AniDeskApplication).container
    private val settings = container.settingsRepository
    private val api = container.apiClient

    private var config = ServerConfig()
    private var initialized = false
    private var loadSeq = 0
    private var detailSeq = 0

    private val _state = MutableStateFlow(DiscoverUiState())
    val state: StateFlow<DiscoverUiState> = _state.asStateFlow()

    init {
        viewModelScope.launch {
            settings.config.distinctUntilChanged().collect { newConfig ->
                val changedServer = newConfig.normalizedUrl != config.normalizedUrl
                val changedToken = newConfig.token != config.token
                config = newConfig
                container.updateToken(newConfig.token)
                _state.update {
                    it.copy(
                        configLoaded = true,
                        configured = newConfig.configured,
                        serverUrl = newConfig.normalizedUrl,
                    )
                }
                if (newConfig.configured) {
                    if (!initialized || changedServer || changedToken) {
                        initialized = true
                        reloadInternal()
                    }
                } else {
                    loadSeq++
                    _state.update {
                        it.copy(
                            items = emptyList(),
                            loading = false,
                            error = null,
                            stale = false,
                            activeQuery = "",
                            detail = null,
                            detailLoading = false,
                            detailError = null,
                        )
                    }
                }
            }
        }
    }

    fun selectSeason(year: Int, season: String) {
        loadSeason(year, season)
    }

    fun search(rawQuery: String) {
        val query = rawQuery.trim()
        if (query.isEmpty()) {
            clearSearch()
            return
        }
        loadSearch(query)
    }

    fun clearSearch() {
        val current = _state.value
        loadSeason(current.year, current.season)
    }

    /** 出错后重试当前列表（搜索或季度）。 */
    fun reload() {
        reloadInternal()
    }

    private fun reloadInternal() {
        val current = _state.value
        if (current.activeQuery.isNotBlank()) {
            loadSearch(current.activeQuery)
        } else {
            loadSeason(current.year, current.season)
        }
    }

    private fun loadSeason(year: Int, season: String) {
        val current = config
        if (!current.configured) return
        val seq = ++loadSeq
        _state.update {
            it.copy(
                year = year,
                season = season,
                activeQuery = "",
                loading = true,
                error = null,
                stale = false,
            )
        }
        viewModelScope.launch {
            when (val result = api.getSeason(current.normalizedUrl, current.token, year, season)) {
                is ApiResult.Success -> if (seq == loadSeq) {
                    val response = result.value
                    _state.update {
                        it.copy(
                            loading = false,
                            items = response.items,
                            error = null,
                            stale = response.stale,
                            cached = response.cached,
                        )
                    }
                }
                is ApiResult.Failure -> if (seq == loadSeq) {
                    _state.update {
                        it.copy(loading = false, items = emptyList(), error = result.message)
                    }
                }
            }
        }
    }

    private fun loadSearch(query: String) {
        val current = config
        if (!current.configured) return
        val seq = ++loadSeq
        _state.update {
            it.copy(activeQuery = query, loading = true, error = null, stale = false)
        }
        viewModelScope.launch {
            when (val result = api.searchCatalog(current.normalizedUrl, current.token, query)) {
                is ApiResult.Success -> if (seq == loadSeq) {
                    val response = result.value
                    _state.update {
                        it.copy(
                            loading = false,
                            items = response.items,
                            error = null,
                            stale = response.stale,
                            cached = response.cached,
                        )
                    }
                }
                is ApiResult.Failure -> if (seq == loadSeq) {
                    _state.update {
                        it.copy(loading = false, items = emptyList(), error = result.message)
                    }
                }
            }
        }
    }

    fun openDetail(item: CatalogItem) {
        val current = config
        val seq = ++detailSeq
        _state.update { it.copy(detail = item, detailLoading = true, detailError = null) }
        if (!current.configured || item.bgmId <= 0) {
            _state.update { it.copy(detailLoading = false) }
            return
        }
        viewModelScope.launch {
            when (val result = api.getSubject(current.normalizedUrl, current.token, item.bgmId)) {
                is ApiResult.Success -> if (seq == detailSeq) {
                    _state.update {
                        it.copy(detail = result.value.item, detailLoading = false, detailError = null)
                    }
                }
                is ApiResult.Failure -> if (seq == detailSeq) {
                    _state.update { it.copy(detailLoading = false, detailError = result.message) }
                }
            }
        }
    }

    fun retryDetail() {
        _state.value.detail?.let { openDetail(it) }
    }

    fun closeDetail() {
        detailSeq++
        _state.update { it.copy(detail = null, detailLoading = false, detailError = null) }
    }
}

private fun defaultYear(): Int = Calendar.getInstance().get(Calendar.YEAR)

private fun defaultSeason(): String = when (Calendar.getInstance().get(Calendar.MONTH)) {
    in 0..2 -> "WINTER"
    in 3..5 -> "SPRING"
    in 6..8 -> "SUMMER"
    else -> "FALL"
}