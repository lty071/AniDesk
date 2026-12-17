package com.anidesk.mobile.ui.settings

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import coil.annotation.ExperimentalCoilApi
import com.anidesk.mobile.AniDeskApplication
import com.anidesk.mobile.data.ApiClient
import com.anidesk.mobile.data.ApiResult
import com.anidesk.mobile.data.SettingsRepository
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class SettingsUiState(
    val serverUrl: String = "",
    val token: String = "",
    val loaded: Boolean = false,
    val saving: Boolean = false,
    val testing: Boolean = false,
    val clearingCache: Boolean = false,
    val message: String? = null,
    val messageIsError: Boolean = false,
)

class SettingsViewModel(application: Application) : AndroidViewModel(application) {
    private val container = (application as AniDeskApplication).container
    private val repository = SettingsRepository(application)
    private val api = ApiClient()

    private val _state = MutableStateFlow(SettingsUiState())
    val state: StateFlow<SettingsUiState> = _state.asStateFlow()

    init {
        viewModelScope.launch {
            val config = repository.config.first()
            _state.update {
                it.copy(serverUrl = config.serverUrl, token = config.token, loaded = true)
            }
        }
    }

    fun onServerUrlChange(value: String) {
        _state.update { it.copy(serverUrl = value, message = null) }
    }

    fun onTokenChange(value: String) {
        _state.update { it.copy(token = value, message = null) }
    }

    fun save() {
        val current = _state.value
        val normalized = ApiClient.normalizeBaseUrl(current.serverUrl)
        if (normalized == null) {
            _state.update {
                it.copy(message = "服务器地址格式不正确，例如 http://sync.example.invalid:8000", messageIsError = true)
            }
            return
        }
        viewModelScope.launch {
            _state.update { it.copy(saving = true) }
            repository.save(normalized, current.token)
            _state.update {
                it.copy(
                    serverUrl = normalized,
                    token = current.token.trim(),
                    saving = false,
                    message = "已保存",
                    messageIsError = false,
                )
            }
        }
    }

    @OptIn(ExperimentalCoilApi::class)
    fun clearImageCache() {
        if (_state.value.clearingCache) return
        viewModelScope.launch {
            _state.update { it.copy(clearingCache = true, message = null) }
            val ok = withContext(Dispatchers.IO) {
                try {
                    container.imageLoader.diskCache?.clear()
                    container.imageLoader.memoryCache?.clear()
                    true
                } catch (_: Exception) {
                    false
                }
            }
            _state.update {
                it.copy(
                    clearingCache = false,
                    message = if (ok) "已清除本机封面缓存" else "清除缓存失败",
                    messageIsError = !ok,
                )
            }
        }
    }

    fun testConnection() {
        val current = _state.value
        val base = ApiClient.normalizeBaseUrl(current.serverUrl)
        if (base == null) {
            _state.update {
                it.copy(message = "请先填写格式正确的服务器地址", messageIsError = true)
            }
            return
        }
        viewModelScope.launch {
            _state.update { it.copy(testing = true, message = null) }
            when (val result = api.health(base)) {
                is ApiResult.Success -> _state.update {
                    it.copy(
                        testing = false,
                        message = "连接成功：${result.value.service} ${result.value.version}",
                        messageIsError = false,
                    )
                }
                is ApiResult.Failure -> _state.update {
                    it.copy(testing = false, message = result.message, messageIsError = true)
                }
            }
        }
    }
}