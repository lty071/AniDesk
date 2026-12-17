package com.anidesk.mobile.ui.library

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.painter.ColorPainter
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import coil.request.ImageRequest
import com.anidesk.mobile.data.ApiClient
import com.anidesk.mobile.data.BacklogItem
import com.anidesk.mobile.data.FollowItem
import com.anidesk.mobile.data.ProgressItem
import com.anidesk.mobile.data.ProgressUpdate
import com.anidesk.mobile.ui.player.PlaybackTarget
import com.anidesk.mobile.ui.player.PlayerRequest
import com.anidesk.mobile.ui.player.buildBacklogRequest
import com.anidesk.mobile.ui.player.buildFollowRequest
import com.anidesk.mobile.ui.player.toRequest
import com.anidesk.mobile.ui.player.PlaybackLinksSheet
import com.anidesk.mobile.ui.player.PlaybackViewModel
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

enum class LibraryKind { Following, Backlog }

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LibraryScreen(
    kind: LibraryKind,
    viewModel: LibraryViewModel,
    playbackViewModel: PlaybackViewModel,
    onOpenSettings: () -> Unit,
    onPlay: (PlayerRequest) -> Unit,
) {
    val state by viewModel.state.collectAsState()
    val title = if (kind == LibraryKind.Following) "追番" else "补番"
    val count = if (kind == LibraryKind.Following) state.follows.size else state.backlog.size

    var sheetFollow by remember { mutableStateOf<FollowItem?>(null) }
    var progressFollow by remember { mutableStateOf<FollowItem?>(null) }
    var removeFollowTarget by remember { mutableStateOf<FollowItem?>(null) }
    var sheetBacklog by remember { mutableStateOf<BacklogItem?>(null) }
    var watchBacklogTarget by remember { mutableStateOf<BacklogItem?>(null) }
    var removeBacklogTarget by remember { mutableStateOf<BacklogItem?>(null) }
    var linksTarget by remember { mutableStateOf<PlaybackTarget?>(null) }

    Column(modifier = Modifier.fillMaxSize()) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(start = 16.dp, end = 8.dp, top = 12.dp, bottom = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text("$title ($count)", style = MaterialTheme.typography.headlineSmall)
                Text(
                    subtitleText(state),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (state.loading || state.refreshing) {
                CircularProgressIndicator(modifier = Modifier.size(22.dp), strokeWidth = 2.dp)
                Spacer(Modifier.width(12.dp))
            } else if (state.configured) {
                IconButton(
                    onClick = { viewModel.refresh(force = true) },
                    enabled = !state.loading && !state.refreshing,
                ) {
                    Icon(Icons.Filled.Refresh, contentDescription = "刷新")
                }
            }
        }

        state.error?.let { error ->
            Surface(
                color = MaterialTheme.colorScheme.errorContainer,
                contentColor = MaterialTheme.colorScheme.onErrorContainer,
                shape = MaterialTheme.shapes.medium,
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 6.dp),
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.padding(start = 12.dp, end = 4.dp, top = 4.dp, bottom = 4.dp),
                ) {
                    Text(
                        text = error,
                        style = MaterialTheme.typography.bodySmall,
                        modifier = Modifier
                            .weight(1f)
                            .padding(vertical = 8.dp),
                    )
                    if (state.configured) {
                        TextButton(onClick = { viewModel.refresh(force = true) }) { Text("重试") }
                    }
                }
            }
        }

        state.notice?.let { notice ->
            val containerColor = if (state.noticeIsError) {
                MaterialTheme.colorScheme.errorContainer
            } else {
                MaterialTheme.colorScheme.secondaryContainer
            }
            val contentColor = if (state.noticeIsError) {
                MaterialTheme.colorScheme.onErrorContainer
            } else {
                MaterialTheme.colorScheme.onSecondaryContainer
            }
            Surface(
                color = containerColor,
                contentColor = contentColor,
                shape = MaterialTheme.shapes.medium,
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 6.dp),
            ) {
                Text(
                    text = notice,
                    style = MaterialTheme.typography.bodySmall,
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(12.dp),
                )
            }
        }

        Box(modifier = Modifier.fillMaxWidth().weight(1f)) {
            when {
                !state.configLoaded -> CenteredProgress()
                !state.configured -> EmptyHint(
                    title = "还没有配置服务器",
                    message = "请先在设置页填写服务器地址和访问令牌。",
                    actionLabel = "去设置",
                    onAction = onOpenSettings,
                )
                state.loading && state.rev == null -> CenteredProgress()
                else -> PullToRefreshBox(
                    isRefreshing = state.refreshing,
                    onRefresh = { viewModel.refresh(force = true) },
                    modifier = Modifier.fillMaxSize(),
                ) {
                    if (count == 0) {
                        Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                            Text(
                                text = if (kind == LibraryKind.Following) "还没有追番记录" else "补番名单是空的",
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    } else {
                        LazyColumn(
                            modifier = Modifier.fillMaxSize(),
                            contentPadding = PaddingValues(bottom = 16.dp),
                        ) {
                            if (kind == LibraryKind.Following) {
                                items(state.follows, key = { it.animeId }) { item ->
                                    FollowRow(
                                        item = item,
                                        progress = state.progress[item.animeId],
                                        serverUrl = state.serverUrl,
                                        onClick = { sheetFollow = item },
                                    )
                                    HorizontalDivider(modifier = Modifier.padding(horizontal = 16.dp))
                                }
                            } else {
                                items(state.backlog, key = { it.animeId }) { item ->
                                    BacklogRow(
                                        item = item,
                                        serverUrl = state.serverUrl,
                                        onClick = { sheetBacklog = item },
                                    )
                                    HorizontalDivider(modifier = Modifier.padding(horizontal = 16.dp))
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // ---------- 追番：底部菜单 ----------
    sheetFollow?.let { item ->
        ModalBottomSheet(onDismissRequest = { sheetFollow = null }) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(start = 20.dp, end = 20.dp, bottom = 24.dp),
            ) {
                Text(
                    text = item.displayTitle,
                    style = MaterialTheme.typography.titleMedium,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
                Spacer(Modifier.height(8.dp))
                SheetAction("内置播放", onClick = {
                    sheetFollow = null
                    onPlay(buildFollowRequest(item, state.progress[item.animeId]))
                })
                SheetAction("播放地址管理", onClick = {
                    sheetFollow = null
                    linksTarget = followPlaybackTarget(item, state.progress[item.animeId])
                })
                SheetAction("更新观看进度", onClick = {
                    sheetFollow = null
                    viewModel.clearWriteError()
                    progressFollow = item
                })
                SheetAction("取消追番", danger = true, onClick = {
                    sheetFollow = null
                    viewModel.clearWriteError()
                    removeFollowTarget = item
                })
            }
        }
    }

    progressFollow?.let { item ->
        ProgressEditorDialog(
            item = item,
            progress = state.progress[item.animeId],
            writing = state.writing,
            serverError = state.writeError,
            onDismiss = {
                if (!state.writing) {
                    progressFollow = null
                    viewModel.clearWriteError()
                }
            },
            onConfirm = { episode, completed, positionSeconds ->
                val update = if (completed) {
                    ProgressUpdate(
                        title = item.displayTitle,
                        watchedEpisode = episode,
                        lastWatchedEpisode = episode,
                        lastPositionSeconds = 0.0,
                        lastWatchCompleted = true,
                    )
                } else {
                    ProgressUpdate(
                        title = item.displayTitle,
                        lastWatchedEpisode = episode,
                        lastPositionSeconds = positionSeconds,
                        lastWatchCompleted = false,
                    )
                }
                viewModel.updateProgress(item.animeId, update) {
                    progressFollow = null
                }
            },
        )
    }

    removeFollowTarget?.let { item ->
        ConfirmRemoveDialog(
            title = "取消追番？",
            itemTitle = item.displayTitle,
            listName = "追番名单",
            actionLabel = "取消追番",
            writing = state.writing,
            serverError = state.writeError,
            onDismiss = {
                if (!state.writing) {
                    removeFollowTarget = null
                    viewModel.clearWriteError()
                }
            },
            onConfirm = {
                viewModel.removeFollow(item.animeId) {
                    removeFollowTarget = null
                }
            },
        )
    }

    // ---------- 补番：底部菜单 ----------
    sheetBacklog?.let { item ->
        ModalBottomSheet(onDismissRequest = { sheetBacklog = null }) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(start = 20.dp, end = 20.dp, bottom = 24.dp),
            ) {
                Text(
                    text = item.displayTitle,
                    style = MaterialTheme.typography.titleMedium,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
                Spacer(Modifier.height(8.dp))
                SheetAction("内置播放", onClick = {
                    sheetBacklog = null
                    onPlay(buildBacklogRequest(item, state.progress[item.animeId]))
                })
                SheetAction("播放地址管理", onClick = {
                    sheetBacklog = null
                    linksTarget = backlogPlaybackTarget(item, state.progress[item.animeId])
                })
                SheetAction("修改已看集数", onClick = {
                    sheetBacklog = null
                    viewModel.clearWriteError()
                    watchBacklogTarget = item
                })
                SheetAction("移出补番", danger = true, onClick = {
                    sheetBacklog = null
                    viewModel.clearWriteError()
                    removeBacklogTarget = item
                })
            }
        }
    }

    watchBacklogTarget?.let { item ->
        BacklogEditorDialog(
            item = item,
            writing = state.writing,
            serverError = state.writeError,
            onDismiss = {
                if (!state.writing) {
                    watchBacklogTarget = null
                    viewModel.clearWriteError()
                }
            },
            onConfirm = { watched ->
                viewModel.updateBacklogWatched(item.animeId, watched) {
                    watchBacklogTarget = null
                }
            },
        )
    }

    removeBacklogTarget?.let { item ->
        ConfirmRemoveDialog(
            title = "移出补番？",
            itemTitle = item.displayTitle,
            listName = "补番名单",
            actionLabel = "移出补番",
            writing = state.writing,
            serverError = state.writeError,
            onDismiss = {
                if (!state.writing) {
                    removeBacklogTarget = null
                    viewModel.clearWriteError()
                }
            },
            onConfirm = {
                viewModel.removeBacklog(item.animeId) {
                    removeBacklogTarget = null
                }
            },
        )
    }

    linksTarget?.let { target ->
        PlaybackLinksSheet(
            target = target,
            viewModel = playbackViewModel,
            onDismiss = { linksTarget = null },
            onPlay = { link ->
                linksTarget = null
                onPlay(target.toRequest(preferredLinkId = link.id))
            },
        )
    }
}

private fun followPlaybackTarget(item: FollowItem, progress: ProgressItem?): PlaybackTarget = PlaybackTarget(
    animeId = item.animeId,
    title = item.displayTitle,
    titleCn = item.titleCn,
    titleNative = item.titleNative,
    seasonYear = item.seasonYear,
    startDate = "",
    watchedEpisode = progress?.watchedEpisode ?: 0,
    lastWatchedEpisode = progress?.lastWatchedEpisode ?: 0,
    lastPositionSeconds = progress?.lastPositionSeconds ?: 0.0,
    lastWatchCompleted = progress?.lastWatchCompleted ?: false,
    lastWatchedAt = progress?.lastWatchedAt.orEmpty(),
    inLibrary = true,
)

private fun backlogPlaybackTarget(item: BacklogItem, progress: ProgressItem?): PlaybackTarget = PlaybackTarget(
    animeId = item.animeId,
    title = item.displayTitle,
    titleCn = item.titleCn,
    titleNative = item.titleNative,
    seasonYear = 0,
    startDate = "",
    watchedEpisode = progress?.watchedEpisode ?: 0,
    backlogWatchedEpisode = item.watchedEpisode,
    lastWatchedEpisode = progress?.lastWatchedEpisode ?: 0,
    lastPositionSeconds = progress?.lastPositionSeconds ?: 0.0,
    lastWatchCompleted = progress?.lastWatchCompleted ?: false,
    lastWatchedAt = progress?.lastWatchedAt.orEmpty(),
    inLibrary = true,
)

@Composable
private fun SheetAction(label: String, danger: Boolean = false, onClick: () -> Unit) {
    TextButton(
        onClick = onClick,
        modifier = Modifier
            .fillMaxWidth()
            .height(48.dp),
    ) {
        Text(
            text = label,
            color = if (danger) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.primary,
        )
    }
}

@Composable
private fun ProgressEditorDialog(
    item: FollowItem,
    progress: ProgressItem?,
    writing: Boolean,
    serverError: String?,
    onDismiss: () -> Unit,
    onConfirm: (episode: Int, completed: Boolean, positionSeconds: Double) -> Unit,
) {
    val initialEpisode = (progress?.lastWatchedEpisode ?: 0).takeIf { it > 0 }
        ?: progress?.watchedEpisode?.takeIf { it > 0 }
        ?: 1
    var episodeText by remember(item.animeId) { mutableStateOf(initialEpisode.toString()) }
    var completed by remember(item.animeId) { mutableStateOf(progress?.lastWatchCompleted ?: true) }
    var positionText by remember(item.animeId) {
        mutableStateOf(formatPositionInput(progress?.lastPositionSeconds ?: 0.0))
    }
    var inputError by remember(item.animeId) { mutableStateOf<String?>(null) }

    AlertDialog(
        onDismissRequest = { if (!writing) onDismiss() },
        title = { Text("更新观看进度") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(
                    text = item.displayTitle,
                    style = MaterialTheme.typography.bodyMedium,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
                OutlinedTextField(
                    value = episodeText,
                    onValueChange = { value ->
                        episodeText = value.filter { it.isDigit() }.take(5)
                        inputError = null
                    },
                    label = { Text("看到第几集") },
                    singleLine = true,
                    enabled = !writing,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                    modifier = Modifier.fillMaxWidth(),
                )
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Switch(
                        checked = completed,
                        onCheckedChange = { completed = it },
                        enabled = !writing,
                    )
                    Spacer(Modifier.width(10.dp))
                    Column(modifier = Modifier.weight(1f)) {
                        Text("这一集已看完", style = MaterialTheme.typography.bodyMedium)
                        Text(
                            text = if (completed) "已看集数会记为这一集" else "会记录下面的续播位置",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                }
                if (!completed) {
                    OutlinedTextField(
                        value = positionText,
                        onValueChange = { value ->
                            positionText = value.take(8)
                            inputError = null
                        },
                        label = { Text("看到位置（分:秒）") },
                        placeholder = { Text("例如 22:48") },
                        singleLine = true,
                        enabled = !writing,
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
                (inputError ?: serverError)?.let { message ->
                    Text(
                        text = message,
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
            }
        },
        confirmButton = {
            TextButton(
                enabled = !writing,
                onClick = {
                    val episode = episodeText.toIntOrNull()
                    if (episode == null || episode < 1) {
                        inputError = "请输入大于 0 的集数"
                        return@TextButton
                    }
                    val position = if (completed) 0.0 else parsePositionSeconds(positionText)
                    if (position == null) {
                        inputError = "续播位置格式不对，请按 分:秒 填写，例如 22:48"
                        return@TextButton
                    }
                    if (position > 24 * 3600) {
                        inputError = "续播位置看起来太大了，请检查"
                        return@TextButton
                    }
                    onConfirm(episode, completed, position)
                },
            ) { Text(if (writing) "提交中…" else "保存") }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, enabled = !writing) { Text("取消") }
        },
    )
}

@Composable
private fun BacklogEditorDialog(
    item: BacklogItem,
    writing: Boolean,
    serverError: String?,
    onDismiss: () -> Unit,
    onConfirm: (watchedEpisode: Int) -> Unit,
) {
    var text by remember(item.animeId) { mutableStateOf(item.watchedEpisode.toString()) }
    var inputError by remember(item.animeId) { mutableStateOf<String?>(null) }

    AlertDialog(
        onDismissRequest = { if (!writing) onDismiss() },
        title = { Text("修改已看集数") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(
                    text = item.displayTitle,
                    style = MaterialTheme.typography.bodyMedium,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
                OutlinedTextField(
                    value = text,
                    onValueChange = { value ->
                        text = value.filter { it.isDigit() }.take(5)
                        inputError = null
                    },
                    label = { Text("已看集数") },
                    singleLine = true,
                    enabled = !writing,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                    modifier = Modifier.fillMaxWidth(),
                )
                (inputError ?: serverError)?.let { message ->
                    Text(
                        text = message,
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
            }
        },
        confirmButton = {
            TextButton(
                enabled = !writing,
                onClick = {
                    val watched = text.toIntOrNull()
                    if (watched == null || watched < 0) {
                        inputError = "请输入 0 或更大的整数"
                        return@TextButton
                    }
                    onConfirm(watched)
                },
            ) { Text(if (writing) "提交中…" else "保存") }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, enabled = !writing) { Text("取消") }
        },
    )
}

@Composable
private fun ConfirmRemoveDialog(
    title: String,
    itemTitle: String,
    listName: String,
    actionLabel: String,
    writing: Boolean,
    serverError: String?,
    onDismiss: () -> Unit,
    onConfirm: () -> Unit,
) {
    AlertDialog(
        onDismissRequest = { if (!writing) onDismiss() },
        title = { Text(title) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("将从$listName 移除「$itemTitle」，同时删除该作品的观看进度，其他设备同步后也会生效。")
                serverError?.let { message ->
                    Text(
                        text = message,
                        color = MaterialTheme.colorScheme.error,
                        style = MaterialTheme.typography.bodySmall,
                    )
                }
            }
        },
        confirmButton = {
            TextButton(onClick = onConfirm, enabled = !writing) {
                Text(
                    text = if (writing) "处理中…" else actionLabel,
                    color = MaterialTheme.colorScheme.error,
                )
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, enabled = !writing) { Text("取消") }
        },
    )
}

@Composable
private fun CenteredProgress() {
    Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
        CircularProgressIndicator()
    }
}

@Composable
private fun EmptyHint(
    title: String,
    message: String,
    actionLabel: String,
    onAction: () -> Unit,
) {
    Column(
        modifier = Modifier.fillMaxSize().padding(24.dp),
        verticalArrangement = Arrangement.Center,
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Text(title, style = MaterialTheme.typography.titleMedium)
        Spacer(Modifier.height(6.dp))
        Text(
            text = message,
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(Modifier.height(14.dp))
        Button(onClick = onAction) { Text(actionLabel) }
    }
}

@Composable
private fun CoverImage(serverUrl: String, animeId: String, title: String) {
    val context = LocalContext.current
    val placeholder = ColorPainter(MaterialTheme.colorScheme.surfaceVariant)
    AsyncImage(
        model = ImageRequest.Builder(context)
            .data(ApiClient.thumbUrl(serverUrl, animeId, 200))
            .crossfade(true)
            .build(),
        contentDescription = title,
        modifier = Modifier
            .width(128.dp)
            .aspectRatio(16f / 9f)
            .clip(RoundedCornerShape(8.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant),
        contentScale = ContentScale.Crop,
        placeholder = placeholder,
        error = placeholder,
    )
}

@Composable
private fun FollowRow(
    item: FollowItem,
    progress: ProgressItem?,
    serverUrl: String,
    onClick: () -> Unit,
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .padding(start = 16.dp, end = 4.dp, top = 10.dp, bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CoverImage(serverUrl = serverUrl, animeId = item.animeId, title = item.displayTitle)
        Spacer(Modifier.width(12.dp))
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = item.displayTitle,
                style = MaterialTheme.typography.titleMedium,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
            if (item.titleNative.isNotBlank() && item.titleNative != item.displayTitle) {
                Text(
                    text = item.titleNative,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Spacer(Modifier.height(3.dp))
            Text(
                text = progressText(progress),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.primary,
                fontWeight = FontWeight.Medium,
            )
            val season = seasonText(item.seasonYear, item.season)
            if (season.isNotBlank()) {
                Text(
                    text = season,
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        Icon(
            imageVector = Icons.Filled.MoreVert,
            contentDescription = "操作",
            tint = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 8.dp),
        )
    }
}

@Composable
private fun BacklogRow(
    item: BacklogItem,
    serverUrl: String,
    onClick: () -> Unit,
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .padding(start = 16.dp, end = 4.dp, top = 10.dp, bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CoverImage(serverUrl = serverUrl, animeId = item.animeId, title = item.displayTitle)
        Spacer(Modifier.width(12.dp))
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = item.displayTitle,
                style = MaterialTheme.typography.titleMedium,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
            if (item.titleNative.isNotBlank() && item.titleNative != item.displayTitle) {
                Text(
                    text = item.titleNative,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Spacer(Modifier.height(3.dp))
            Text(
                text = "已看 ${item.watchedEpisode} 集",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.primary,
                fontWeight = FontWeight.Medium,
            )
        }
        Icon(
            imageVector = Icons.Filled.MoreVert,
            contentDescription = "操作",
            tint = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 8.dp),
        )
    }
}

private fun subtitleText(state: LibraryUiState): String = when {
    !state.configLoaded -> "加载中…"
    !state.configured -> "未配置服务器"
    state.lastUpdatedMillis != null ->
        "更新于 ${formatTime(state.lastUpdatedMillis)} · rev ${state.rev ?: 0}"
    state.loading -> "正在加载…"
    else -> "下拉可刷新"
}

private fun progressText(progress: ProgressItem?): String {
    if (progress == null) return "暂无观看记录"
    val ep = maxOf(progress.lastWatchedEpisode, progress.watchedEpisode)
    if (ep <= 0) return "暂无观看记录"
    if (progress.lastWatchedEpisode >= ep) {
        if (progress.lastWatchCompleted) return "看到第 $ep 集 · 已看完"
        if (progress.lastPositionSeconds > 1) {
            return "看到第 $ep 集 · 续播 ${formatPosition(progress.lastPositionSeconds)}"
        }
    }
    return "已看 $ep 集"
}

private fun formatPosition(seconds: Double): String {
    val total = seconds.toLong().coerceAtLeast(0)
    val h = total / 3600
    val m = (total % 3600) / 60
    val s = total % 60
    return if (h > 0) {
        String.format(Locale.US, "%d:%02d:%02d", h, m, s)
    } else {
        String.format(Locale.US, "%d:%02d", m, s)
    }
}

/** 编辑框用的“分:秒”格式；不足 1 秒时返回空字符串。 */
private fun formatPositionInput(seconds: Double): String {
    val total = seconds.toLong()
    if (total <= 0) return ""
    val h = total / 3600
    val m = (total % 3600) / 60
    val s = total % 60
    return if (h > 0) {
        String.format(Locale.US, "%d:%02d:%02d", h, m, s)
    } else {
        String.format(Locale.US, "%02d:%02d", m, s)
    }
}

/** 解析 "22:48" / "1:02:03" / 纯秒数；空字符串按 0 秒处理，格式不对返回 null。 */
private fun parsePositionSeconds(text: String): Double? {
    val value = text.trim().replace('：', ':')
    if (value.isEmpty()) return 0.0
    val parts = value.split(':')
    if (parts.size > 3) return null
    val nums = parts.map { it.toLongOrNull() ?: return null }
    if (nums.any { it < 0 }) return null
    val total = when (nums.size) {
        1 -> nums[0]
        2 -> nums[0] * 60 + nums[1]
        else -> nums[0] * 3600 + nums[1] * 60 + nums[2]
    }
    return total.toDouble()
}

private fun seasonText(year: Int, season: String): String {
    val seasonCn = when (season.uppercase()) {
        "WINTER" -> "冬季"
        "SPRING" -> "春季"
        "SUMMER" -> "夏季"
        "FALL" -> "秋季"
        else -> season
    }
    return when {
        year > 0 && seasonCn.isNotBlank() -> "$year 年 · $seasonCn"
        year > 0 -> "$year 年"
        else -> seasonCn
    }
}

private fun formatTime(millis: Long): String =
    SimpleDateFormat("MM-dd HH:mm", Locale.getDefault()).format(Date(millis))