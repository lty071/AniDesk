package com.anidesk.mobile.ui.player

import com.anidesk.mobile.data.BacklogItem
import com.anidesk.mobile.data.CatalogItem
import com.anidesk.mobile.data.FollowItem
import com.anidesk.mobile.data.ProgressItem
import java.time.Instant
import java.time.OffsetDateTime

/** 打开播放页所需的上下文。 */
data class PlayerRequest(
    val sessionId: Long,
    val animeId: String,
    val titleCn: String = "",
    val titleNative: String = "",
    val seasonYear: Int = 0,
    val startDate: String = "",
    val watchedEpisode: Int = 0,
    val backlogWatchedEpisode: Int = 0,
    val lastWatchedEpisode: Int = 0,
    val lastPositionSeconds: Double = 0.0,
    val lastWatchCompleted: Boolean = false,
    val lastWatchedAt: String = "",
    val inLibrary: Boolean = true,
    val preferredLinkId: String? = null,
) {
    val displayTitle: String
        get() = titleCn.ifBlank { titleNative.ifBlank { animeId } }
}

/** 播放地址管理面板的上下文。 */
data class PlaybackTarget(
    val animeId: String,
    val title: String,
    val titleCn: String,
    val titleNative: String,
    val seasonYear: Int,
    val startDate: String,
    val watchedEpisode: Int = 0,
    val backlogWatchedEpisode: Int = 0,
    val lastWatchedEpisode: Int = 0,
    val lastPositionSeconds: Double = 0.0,
    val lastWatchCompleted: Boolean = false,
    val lastWatchedAt: String = "",
    val inLibrary: Boolean = true,
) {
    val displayTitle: String
        get() = title.ifBlank { titleCn.ifBlank { titleNative.ifBlank { animeId } } }
}

fun buildFollowRequest(
    item: FollowItem,
    progress: ProgressItem?,
    preferredLinkId: String? = null,
): PlayerRequest = PlayerRequest(
    sessionId = System.nanoTime(),
    animeId = item.animeId,
    titleCn = item.titleCn,
    titleNative = item.titleNative,
    seasonYear = item.seasonYear,
    watchedEpisode = progress?.watchedEpisode ?: 0,
    lastWatchedEpisode = progress?.lastWatchedEpisode ?: 0,
    lastPositionSeconds = progress?.lastPositionSeconds ?: 0.0,
    lastWatchCompleted = progress?.lastWatchCompleted ?: false,
    lastWatchedAt = progress?.lastWatchedAt.orEmpty(),
    inLibrary = true,
    preferredLinkId = preferredLinkId,
)

fun buildBacklogRequest(
    item: BacklogItem,
    progress: ProgressItem?,
    preferredLinkId: String? = null,
): PlayerRequest = PlayerRequest(
    sessionId = System.nanoTime(),
    animeId = item.animeId,
    titleCn = item.titleCn,
    titleNative = item.titleNative,
    watchedEpisode = progress?.watchedEpisode ?: 0,
    backlogWatchedEpisode = item.watchedEpisode,
    lastWatchedEpisode = progress?.lastWatchedEpisode ?: 0,
    lastPositionSeconds = progress?.lastPositionSeconds ?: 0.0,
    lastWatchCompleted = progress?.lastWatchCompleted ?: false,
    lastWatchedAt = progress?.lastWatchedAt.orEmpty(),
    inLibrary = true,
    preferredLinkId = preferredLinkId,
)

fun buildCatalogRequest(
    item: CatalogItem,
    progress: ProgressItem?,
    backlogWatched: Int,
    inLibrary: Boolean,
    preferredLinkId: String? = null,
): PlayerRequest = PlayerRequest(
    sessionId = System.nanoTime(),
    animeId = item.animeId,
    titleCn = item.titleCn,
    titleNative = item.titleNative,
    seasonYear = item.seasonYear,
    startDate = item.startDate,
    watchedEpisode = progress?.watchedEpisode ?: 0,
    backlogWatchedEpisode = backlogWatched,
    lastWatchedEpisode = progress?.lastWatchedEpisode ?: 0,
    lastPositionSeconds = progress?.lastPositionSeconds ?: 0.0,
    lastWatchCompleted = progress?.lastWatchCompleted ?: false,
    lastWatchedAt = progress?.lastWatchedAt.orEmpty(),
    inLibrary = inLibrary,
    preferredLinkId = preferredLinkId,
)

fun PlaybackTarget.toRequest(preferredLinkId: String? = null): PlayerRequest = PlayerRequest(
    sessionId = System.nanoTime(),
    animeId = animeId,
    titleCn = titleCn,
    titleNative = titleNative,
    seasonYear = seasonYear,
    startDate = startDate,
    watchedEpisode = watchedEpisode,
    backlogWatchedEpisode = backlogWatchedEpisode,
    lastWatchedEpisode = lastWatchedEpisode,
    lastPositionSeconds = lastPositionSeconds,
    lastWatchCompleted = lastWatchCompleted,
    lastWatchedAt = lastWatchedAt,
    inLibrary = inLibrary,
    preferredLinkId = preferredLinkId,
)

fun parseIsoMillis(raw: String): Long {
    val text = raw.trim()
    if (text.isEmpty()) return 0L
    return runCatching { OffsetDateTime.parse(text).toInstant().toEpochMilli() }
        .getOrElse { runCatching { Instant.parse(text).toEpochMilli() }.getOrDefault(0L) }
}