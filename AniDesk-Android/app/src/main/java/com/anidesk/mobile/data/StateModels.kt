package com.anidesk.mobile.data

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class FollowItem(
    @SerialName("anime_id") val animeId: String,
    @SerialName("title_cn") val titleCn: String = "",
    @SerialName("title_native") val titleNative: String = "",
    @SerialName("cover_url") val coverUrl: String = "",
    @SerialName("bgm_id") val bgmId: Long? = null,
    @SerialName("season_year") val seasonYear: Int = 0,
    @SerialName("season") val season: String = "",
    @SerialName("added_at") val addedAt: String = "",
    @SerialName("updated_at") val updatedAt: String = "",
) {
    val displayTitle: String
        get() = titleCn.ifBlank { titleNative.ifBlank { animeId } }
}

@Serializable
data class BacklogItem(
    @SerialName("anime_id") val animeId: String,
    @SerialName("title_cn") val titleCn: String = "",
    @SerialName("title_native") val titleNative: String = "",
    @SerialName("cover_url") val coverUrl: String = "",
    @SerialName("bgm_id") val bgmId: Long? = null,
    @SerialName("watched_episode") val watchedEpisode: Int = 0,
    @SerialName("added_at") val addedAt: String = "",
    @SerialName("updated_at") val updatedAt: String = "",
) {
    val displayTitle: String
        get() = titleCn.ifBlank { titleNative.ifBlank { animeId } }
}

@Serializable
data class ProgressItem(
    @SerialName("anime_id") val animeId: String,
    @SerialName("title") val title: String = "",
    @SerialName("watched_episode") val watchedEpisode: Int = 0,
    @SerialName("last_watched_episode") val lastWatchedEpisode: Int = 0,
    @SerialName("last_position_seconds") val lastPositionSeconds: Double = 0.0,
    @SerialName("last_watch_completed") val lastWatchCompleted: Boolean = false,
    @SerialName("last_watched_at") val lastWatchedAt: String = "",
    @SerialName("browser_completed_at") val browserCompletedAt: String = "",
)

@Serializable
data class StateResponse(
    @SerialName("rev") val rev: Int = 0,
    @SerialName("changed") val changed: Boolean = false,
    @SerialName("follows") val follows: List<FollowItem> = emptyList(),
    @SerialName("backlog") val backlog: List<BacklogItem> = emptyList(),
    @SerialName("progress") val progress: List<ProgressItem> = emptyList(),
)

@Serializable
data class StateSnapshot(
    @SerialName("rev") val rev: Int = 0,
    @SerialName("server_url") val serverUrl: String = "",
    @SerialName("saved_at") val savedAtMillis: Long = 0L,
    @SerialName("follows") val follows: List<FollowItem> = emptyList(),
    @SerialName("backlog") val backlog: List<BacklogItem> = emptyList(),
    @SerialName("progress") val progress: List<ProgressItem> = emptyList(),
)

/** PUT /api/progress/{anime_id} 请求体；为 null 的字段不会发送（服务端保留原值）。 */
@Serializable
data class ProgressUpdate(
    val title: String? = null,
    @SerialName("watched_episode") val watchedEpisode: Int? = null,
    @SerialName("last_watched_episode") val lastWatchedEpisode: Int? = null,
    @SerialName("last_position_seconds") val lastPositionSeconds: Double? = null,
    @SerialName("last_watch_completed") val lastWatchCompleted: Boolean? = null,
)

/** PUT /api/backlog/{anime_id} 请求体；只发送需要改的已看集数，服务端保留其他字段。 */
@Serializable
data class BacklogUpdate(
    @SerialName("watched_episode") val watchedEpisode: Int,
)

/** PUT / DELETE 接口的响应（字段按接口不同只返回其中一部分）。 */
@Serializable
data class WriteResponse(
    @SerialName("applied") val applied: Boolean = false,
    @SerialName("removed") val removed: Boolean = false,
    @SerialName("rev") val rev: Int = 0,
)

/** 目录条目：季度 / 搜索返回的条目（不含 summary），详情接口的条目带 summary。 */
@Serializable
data class CatalogItem(
    @SerialName("anime_id") val animeId: String = "",
    @SerialName("bgm_id") val bgmId: Int = 0,
    @SerialName("title_cn") val titleCn: String = "",
    @SerialName("title_native") val titleNative: String = "",
    @SerialName("cover_url") val coverUrl: String = "",
    @SerialName("season_year") val seasonYear: Int = 0,
    @SerialName("season") val season: String = "",
    @SerialName("start_date") val startDate: String = "",
    @SerialName("status") val status: String = "",
    @SerialName("thumb_url") val thumbUrl: String = "",
    val summary: String = "",
) {
    val displayTitle: String
        get() = titleCn.ifBlank { titleNative.ifBlank { animeId } }
}

@Serializable
data class CatalogSeasonResponse(
    val year: Int = 0,
    val season: String = "",
    val items: List<CatalogItem> = emptyList(),
    @SerialName("fetched_at") val fetchedAt: String = "",
    val cached: Boolean = false,
    val stale: Boolean = false,
)

@Serializable
data class CatalogSearchResponse(
    val query: String = "",
    val items: List<CatalogItem> = emptyList(),
    @SerialName("fetched_at") val fetchedAt: String = "",
    val cached: Boolean = false,
    val stale: Boolean = false,
)

@Serializable
data class CatalogSubjectResponse(
    val item: CatalogItem,
    @SerialName("fetched_at") val fetchedAt: String = "",
    val cached: Boolean = false,
    val stale: Boolean = false,
)

/** PUT /api/follows/{anime_id} 请求体：加入追番时带上的作品元数据。 */
@Serializable
data class FollowUpsert(
    @SerialName("title_cn") val titleCn: String = "",
    @SerialName("title_native") val titleNative: String = "",
    @SerialName("cover_url") val coverUrl: String = "",
    @SerialName("bgm_id") val bgmId: Long? = null,
    @SerialName("season_year") val seasonYear: Int = 0,
    val season: String = "",
)

/** PUT /api/backlog/{anime_id} 请求体：加入补番时带上的作品元数据。 */
@Serializable
data class BacklogUpsert(
    @SerialName("title_cn") val titleCn: String = "",
    @SerialName("title_native") val titleNative: String = "",
    @SerialName("cover_url") val coverUrl: String = "",
    @SerialName("bgm_id") val bgmId: Long? = null,
    @SerialName("watched_episode") val watchedEpisode: Int = 0,
)