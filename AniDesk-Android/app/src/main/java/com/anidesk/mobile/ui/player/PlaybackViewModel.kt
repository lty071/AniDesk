package com.anidesk.mobile.ui.player

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.anidesk.mobile.AniDeskApplication
import com.anidesk.mobile.data.AutoMatchOutcome
import com.anidesk.mobile.data.PlaybackLink
import com.anidesk.mobile.data.PlaybackStore
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

data class MatchUiState(
    val matching: Boolean = false,
    val message: String? = null,
    val isError: Boolean = false,
)

class PlaybackViewModel(application: Application) : AndroidViewModel(application) {
    private val container = (application as AniDeskApplication).container
    private val store = container.playbackStore
    private val repository = container.playbackRepository

    val links: StateFlow<Map<String, List<PlaybackLink>>> = store.links
    val watch: StateFlow<Map<String, com.anidesk.mobile.data.LocalWatch>> = store.watch

    private val _matchStates = MutableStateFlow<Map<String, MatchUiState>>(emptyMap())
    val matchStates: StateFlow<Map<String, MatchUiState>> = _matchStates.asStateFlow()

    fun addLink(animeId: String, name: String, url: String): String? {
        if (!PlaybackStore.isValidHttpUrl(url)) {
            return "请输入 http:// 或 https:// 开头的有效地址"
        }
        store.addLink(animeId, name, url)
        return null
    }

    fun removeLink(animeId: String, linkId: String) {
        store.removeLink(animeId, linkId)
    }

    fun setDefault(animeId: String, linkId: String) {
        store.setDefault(animeId, linkId)
    }

    fun moveLink(animeId: String, linkId: String, moveUp: Boolean) {
        store.moveLink(animeId, linkId, moveUp)
    }

    fun autoMatch(target: PlaybackTarget) {
        if (_matchStates.value[target.animeId]?.matching == true) return
        _matchStates.value = _matchStates.value + (target.animeId to MatchUiState(matching = true))
        viewModelScope.launch {
            val message = when (
                val outcome = repository.autoMatchAndSave(
                    target.animeId,
                    target.titleCn,
                    target.titleNative,
                    target.seasonYear,
                    target.startDate,
                )
            ) {
                is AutoMatchOutcome.Saved -> MatchUiState(message = "已保存 AGE 播放地址：${outcome.matchedTitle}", isError = false)
                is AutoMatchOutcome.Failed -> MatchUiState(message = outcome.message, isError = true)
            }
            _matchStates.value = _matchStates.value + (target.animeId to message)
        }
    }
}