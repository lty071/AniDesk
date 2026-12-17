package com.anidesk.mobile.data

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import java.util.Locale
import java.util.UUID

@Serializable
data class PlaybackLink(
    val id: String,
    val animeId: String,
    val name: String = "",
    val url: String,
    val sortOrder: Int = 0,
    val isDefault: Boolean = false,
    val updatedAt: Long = 0L,
)

@Serializable
data class LocalWatch(
    val url: String = "",
    val episode: Int = 0,
    val positionSeconds: Double = 0.0,
    val completed: Boolean = false,
    val updatedAt: Long = 0L,
)

@Serializable
private data class PlaybackStoreData(
    val links: Map<String, List<PlaybackLink>> = emptyMap(),
    val watch: Map<String, LocalWatch> = emptyMap(),
)

/** 手机端本地保存的播放地址和最近一次观看位置（服务端 0.2.0 没有这些字段）。 */
class PlaybackStore(context: Context) {
    private val prefs = context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }

    private val _links: MutableStateFlow<Map<String, List<PlaybackLink>>>
    private val _watch: MutableStateFlow<Map<String, LocalWatch>>

    val links: StateFlow<Map<String, List<PlaybackLink>>>
    val watch: StateFlow<Map<String, LocalWatch>>

    init {
        val loaded = load()
        _links = MutableStateFlow(loaded.links)
        _watch = MutableStateFlow(loaded.watch)
        links = _links.asStateFlow()
        watch = _watch.asStateFlow()
    }

    fun linksFor(animeId: String): List<PlaybackLink> = _links.value[animeId].orEmpty()

    /** 新增播放地址；同一个地址已存在时直接返回已有记录。 */
    fun addLink(animeId: String, name: String, rawUrl: String): PlaybackLink {
        val url = rawUrl.trim()
        synchronized(this) {
            val existing = _links.value[animeId].orEmpty()
            existing.firstOrNull { it.url.equals(url, ignoreCase = true) }?.let { return it }
            val link = PlaybackLink(
                id = UUID.randomUUID().toString(),
                animeId = animeId,
                name = name.trim().ifBlank { defaultLinkName(url) },
                url = url,
                sortOrder = (existing.maxOfOrNull { it.sortOrder } ?: -1) + 1,
                isDefault = existing.isEmpty(),
                updatedAt = System.currentTimeMillis(),
            )
            val updated = existing + link
            _links.value = _links.value.toMutableMap().apply { put(animeId, updated) }
            persist()
            return link
        }
    }

    fun removeLink(animeId: String, linkId: String) {
        synchronized(this) {
            val existing = _links.value[animeId].orEmpty()
            val remaining = existing.filterNot { it.id == linkId }
            if (remaining.isEmpty()) {
                _links.value = _links.value - animeId
            } else {
                val fixed = if (remaining.none { it.isDefault }) {
                    remaining.mapIndexed { index, item ->
                        if (index == 0) item.copy(isDefault = true) else item
                    }
                } else {
                    remaining
                }
                _links.value = _links.value.toMutableMap().apply { put(animeId, normalizeOrder(fixed)) }
            }
            persist()
        }
    }

    fun setDefault(animeId: String, linkId: String) {
        synchronized(this) {
            val existing = _links.value[animeId].orEmpty()
            if (existing.none { it.id == linkId }) return
            val updated = existing.map { it.copy(isDefault = it.id == linkId) }
            _links.value = _links.value.toMutableMap().apply { put(animeId, updated) }
            persist()
        }
    }

    fun moveLink(animeId: String, linkId: String, moveUp: Boolean) {
        synchronized(this) {
            val existing = _links.value[animeId].orEmpty().sortedBy { it.sortOrder }
            val index = existing.indexOfFirst { it.id == linkId }
            if (index < 0) return
            val target = if (moveUp) index - 1 else index + 1
            if (target !in existing.indices) return
            val mutable = existing.toMutableList()
            val item = mutable.removeAt(index)
            mutable.add(target, item)
            _links.value = _links.value.toMutableMap().apply { put(animeId, normalizeOrder(mutable)) }
            persist()
        }
    }

    fun saveWatch(animeId: String, state: LocalWatch) {
        synchronized(this) {
            _watch.value = _watch.value.toMutableMap().apply { put(animeId, state) }
            persist()
        }
    }

    private fun normalizeOrder(list: List<PlaybackLink>): List<PlaybackLink> =
        list.mapIndexed { index, link -> link.copy(sortOrder = index) }

    private fun persist() {
        val data = PlaybackStoreData(_links.value, _watch.value)
        prefs.edit().putString(KEY_DATA, json.encodeToString(data)).apply()
    }

    private fun load(): PlaybackStoreData {
        val raw = prefs.getString(KEY_DATA, null) ?: return PlaybackStoreData()
        return runCatching { json.decodeFromString<PlaybackStoreData>(raw) }.getOrElse { PlaybackStoreData() }
    }

    companion object {
        private const val PREFS_NAME = "anidesk_playback"
        private const val KEY_DATA = "data_v1"

        fun isValidHttpUrl(raw: String): Boolean {
            val url = raw.trim().toHttpUrlOrNull() ?: return false
            return url.scheme == "http" || url.scheme == "https"
        }

        private fun defaultLinkName(url: String): String {
            val host = runCatching { url.toHttpUrlOrNull()?.host }.getOrNull().orEmpty()
            return host.ifBlank { "播放地址" }.lowercase(Locale.ROOT)
        }
    }
}