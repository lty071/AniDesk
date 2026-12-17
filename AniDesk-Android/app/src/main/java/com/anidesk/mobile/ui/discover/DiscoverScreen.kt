package com.anidesk.mobile.ui.discover

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Clear
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.anidesk.mobile.data.CatalogItem
import com.anidesk.mobile.ui.player.PlaybackTarget
import com.anidesk.mobile.ui.player.PlayerRequest
import com.anidesk.mobile.ui.player.buildCatalogRequest
import com.anidesk.mobile.ui.player.toRequest
import com.anidesk.mobile.ui.components.ThumbImage
import com.anidesk.mobile.ui.library.LibraryViewModel
import com.anidesk.mobile.ui.player.PlaybackLinksSheet
import com.anidesk.mobile.ui.player.PlaybackViewModel
import java.util.Calendar

private val SEASONS = listOf(
    "WINTER" to "冬季",
    "SPRING" to "春季",
    "SUMMER" to "夏季",
    "FALL" to "秋季",
)

@Composable
fun DiscoverScreen(
    viewModel: DiscoverViewModel,
    libraryViewModel: LibraryViewModel,
    playbackViewModel: PlaybackViewModel,
    onOpenSettings: () -> Unit,
    onPlay: (PlayerRequest) -> Unit,
) {
    val state by viewModel.state.collectAsState()
    val library by libraryViewModel.state.collectAsState()
    val detail = state.detail

    BackHandler(enabled = detail != null) { viewModel.closeDetail() }

    LaunchedEffect(detail?.animeId) {
        if (detail != null) libraryViewModel.clearWriteError()
    }

    if (detail != null) {
        val backlogWatched = library.backlog.firstOrNull { it.animeId == detail.animeId }?.watchedEpisode ?: 0
        val inLibrary = library.follows.any { it.animeId == detail.animeId } ||
            library.backlog.any { it.animeId == detail.animeId }
        SubjectDetailScreen(
            detail = detail,
            loading = state.detailLoading,
            detailError = state.detailError,
            serverUrl = state.serverUrl,
            inFollows = library.follows.any { it.animeId == detail.animeId },
            inBacklog = library.backlog.any { it.animeId == detail.animeId },
            writing = library.writing,
            writeError = library.writeError,
            notice = library.notice,
            noticeIsError = library.noticeIsError,
            playbackViewModel = playbackViewModel,
            onBack = { viewModel.closeDetail() },
            onRetry = { viewModel.retryDetail() },
            onAddFollow = { libraryViewModel.addFollow(detail) {} },
            onAddBacklog = { libraryViewModel.addBacklog(detail) {} },
            onRemoveFollow = { libraryViewModel.removeFollow(detail.animeId) {} },
            onRemoveBacklog = { libraryViewModel.removeBacklog(detail.animeId) {} },
            onPlay = { preferredLinkId ->
                onPlay(
                    buildCatalogRequest(
                        item = detail,
                        progress = library.progress[detail.animeId],
                        backlogWatched = backlogWatched,
                        inLibrary = inLibrary,
                        preferredLinkId = preferredLinkId,
                    )
                )
            },
        )
        return
    }

    val followIds = remember(library.follows) { library.follows.map { it.animeId }.toSet() }
    val backlogIds = remember(library.backlog) { library.backlog.map { it.animeId }.toSet() }
    var queryInput by rememberSaveable { mutableStateOf("") }

    Column(modifier = Modifier.fillMaxSize()) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(start = 16.dp, end = 16.dp, top = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            OutlinedTextField(
                value = queryInput,
                onValueChange = { queryInput = it.take(50) },
                modifier = Modifier.weight(1f),
                placeholder = { Text("搜索番剧标题") },
                singleLine = true,
                enabled = state.configured,
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                keyboardActions = KeyboardActions(onSearch = { viewModel.search(queryInput) }),
                trailingIcon = if (queryInput.isNotEmpty()) {
                    {
                        IconButton(onClick = { queryInput = "" }) {
                            Icon(Icons.Filled.Clear, contentDescription = "清空搜索词")
                        }
                    }
                } else {
                    null
                },
            )
            Button(
                onClick = { viewModel.search(queryInput) },
                enabled = state.configured && queryInput.isNotBlank() && !state.loading,
            ) {
                Text("搜索")
            }
        }

        when {
            !state.configLoaded -> CenteredProgress()
            !state.configured -> DiscoverEmptyHint(
                title = "还没有配置服务器",
                message = "请先在设置页填写服务器地址和访问令牌。",
                actionLabel = "去设置",
                onAction = onOpenSettings,
            )
            else -> {
                if (state.activeQuery.isBlank()) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 8.dp, vertical = 2.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        IconButton(
                            onClick = { viewModel.selectSeason(state.year - 1, state.season) },
                            enabled = state.year > 1990,
                        ) { Text("‹", style = MaterialTheme.typography.titleLarge) }
                        Text(
                            text = "${state.year} 年",
                            style = MaterialTheme.typography.titleMedium,
                            textAlign = TextAlign.Center,
                            modifier = Modifier.weight(1f),
                        )
                        IconButton(
                            onClick = { viewModel.selectSeason(state.year + 1, state.season) },
                            enabled = state.year < maxYear(),
                        ) { Text("›", style = MaterialTheme.typography.titleLarge) }
                    }
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 16.dp),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        SEASONS.forEach { (key, label) ->
                            FilterChip(
                                selected = state.season == key,
                                onClick = { viewModel.selectSeason(state.year, key) },
                                label = { Text(label) },
                            )
                        }
                    }
                }

                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(start = 16.dp, end = 8.dp, top = 8.dp, bottom = 2.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    val header = if (state.activeQuery.isBlank()) {
                        "${seasonLabel(state.season)} · ${state.items.size} 部"
                    } else {
                        "搜索「${state.activeQuery}」· ${state.items.size} 条"
                    }
                    Text(
                        text = header,
                        style = MaterialTheme.typography.titleMedium,
                        modifier = Modifier.weight(1f),
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    if (state.loading) {
                        CircularProgressIndicator(modifier = Modifier.size(22.dp), strokeWidth = 2.dp)
                        Spacer(Modifier.width(12.dp))
                    } else {
                        IconButton(onClick = { viewModel.reload() }) {
                            Icon(Icons.Filled.Refresh, contentDescription = "刷新")
                        }
                    }
                    if (state.activeQuery.isNotBlank()) {
                        TextButton(onClick = {
                            queryInput = ""
                            viewModel.clearSearch()
                        }) { Text("退出搜索") }
                    }
                }

                if (state.stale) {
                    InfoBanner("上游暂时不可用，当前显示的是上次缓存的数据")
                }
                state.error?.let { error ->
                    ErrorBanner(error = error, onRetry = { viewModel.reload() })
                }

                Box(modifier = Modifier.fillMaxWidth().weight(1f)) {
                    when {
                        state.loading && state.items.isEmpty() -> CenteredProgress()
                        state.items.isEmpty() -> {
                            if (state.error == null) {
                                Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                                    Text(
                                        text = if (state.activeQuery.isBlank()) "这一季没有查到番剧" else "没有找到相关番剧",
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    )
                                }
                            }
                        }
                        else -> LazyColumn(
                            modifier = Modifier.fillMaxSize(),
                            contentPadding = PaddingValues(bottom = 16.dp),
                        ) {
                            items(state.items, key = { it.animeId }) { item ->
                                CatalogRow(
                                    item = item,
                                    serverUrl = state.serverUrl,
                                    inFollows = item.animeId in followIds,
                                    inBacklog = item.animeId in backlogIds,
                                    onClick = { viewModel.openDetail(item) },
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

@Composable
private fun CatalogRow(
    item: CatalogItem,
    serverUrl: String,
    inFollows: Boolean,
    inBacklog: Boolean,
    onClick: () -> Unit,
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .padding(horizontal = 16.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        ThumbImage(
            serverUrl = serverUrl,
            animeId = item.animeId,
            title = item.displayTitle,
            size = 200,
            modifier = Modifier.width(128.dp),
        )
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
            val meta = listOf(statusLabel(item.status), item.startDate)
                .filter { it.isNotBlank() }
                .joinToString(" · ")
            if (meta.isNotBlank()) {
                Spacer(Modifier.height(3.dp))
                Text(
                    text = meta,
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (inFollows || inBacklog) {
                val membership = buildList {
                    if (inFollows) add("已在追番")
                    if (inBacklog) add("已在补番")
                }.joinToString(" · ")
                Text(
                    text = membership,
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.primary,
                    fontWeight = FontWeight.Medium,
                )
            }
        }
    }
}

@Composable
private fun SubjectDetailScreen(
    detail: CatalogItem,
    loading: Boolean,
    detailError: String?,
    serverUrl: String,
    inFollows: Boolean,
    inBacklog: Boolean,
    writing: Boolean,
    writeError: String?,
    notice: String?,
    noticeIsError: Boolean,
    playbackViewModel: PlaybackViewModel,
    onBack: () -> Unit,
    onRetry: () -> Unit,
    onAddFollow: () -> Unit,
    onAddBacklog: () -> Unit,
    onRemoveFollow: () -> Unit,
    onRemoveBacklog: () -> Unit,
    onPlay: (preferredLinkId: String?) -> Unit,
) {
    var showLinks by remember(detail.animeId) { mutableStateOf(false) }
    Column(modifier = Modifier.fillMaxSize()) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 4.dp, vertical = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            IconButton(onClick = onBack) {
                Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "返回")
            }
            Text("作品详情", style = MaterialTheme.typography.titleLarge)
        }

        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(start = 16.dp, end = 16.dp, bottom = 24.dp),
        ) {
            Row(verticalAlignment = Alignment.Top) {
                ThumbImage(
                    serverUrl = serverUrl,
                    animeId = detail.animeId,
                    title = detail.displayTitle,
                    size = 400,
                    modifier = Modifier.width(156.dp),
                )
                Spacer(Modifier.width(12.dp))
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = detail.displayTitle,
                        style = MaterialTheme.typography.titleMedium,
                        fontWeight = FontWeight.SemiBold,
                    )
                    if (detail.titleNative.isNotBlank() && detail.titleNative != detail.displayTitle) {
                        Spacer(Modifier.height(2.dp))
                        Text(
                            text = detail.titleNative,
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    val meta = listOf(
                        seasonText(detail.seasonYear, detail.season),
                        detail.startDate,
                        statusLabel(detail.status),
                    ).filter { it.isNotBlank() }.joinToString(" · ")
                    if (meta.isNotBlank()) {
                        Spacer(Modifier.height(6.dp))
                        Text(
                            text = meta,
                            style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    Spacer(Modifier.height(6.dp))
                    val tags = buildList {
                        if (inFollows) add("已在追番")
                        if (inBacklog) add("已在补番")
                    }.joinToString(" · ")
                    if (tags.isNotBlank()) {
                        Text(
                            text = tags,
                            style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.primary,
                            fontWeight = FontWeight.Medium,
                        )
                    }
                }
            }

            Spacer(Modifier.height(14.dp))
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                if (inFollows) {
                    OutlinedButton(
                        onClick = onRemoveFollow,
                        enabled = !writing,
                        modifier = Modifier.weight(1f),
                    ) { Text("取消追番") }
                } else {
                    Button(
                        onClick = onAddFollow,
                        enabled = !writing,
                        modifier = Modifier.weight(1f),
                    ) { Text("加入追番") }
                }
                if (inBacklog) {
                    OutlinedButton(
                        onClick = onRemoveBacklog,
                        enabled = !writing,
                        modifier = Modifier.weight(1f),
                    ) { Text("移出补番") }
                } else {
                    OutlinedButton(
                        onClick = onAddBacklog,
                        enabled = !writing,
                        modifier = Modifier.weight(1f),
                    ) { Text("加入补番") }
                }
            }

            Spacer(Modifier.height(10.dp))
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                Button(
                    onClick = { onPlay(null) },
                    modifier = Modifier.weight(1f),
                ) { Text("内置播放") }
                OutlinedButton(
                    onClick = { showLinks = true },
                    modifier = Modifier.weight(1f),
                ) { Text("播放地址管理") }
            }

            if (showLinks) {
                val target = PlaybackTarget(
                    animeId = detail.animeId,
                    title = detail.displayTitle,
                    titleCn = detail.titleCn,
                    titleNative = detail.titleNative,
                    seasonYear = detail.seasonYear,
                    startDate = detail.startDate,
                    inLibrary = inFollows || inBacklog,
                )
                PlaybackLinksSheet(
                    target = target,
                    viewModel = playbackViewModel,
                    onDismiss = { showLinks = false },
                    onPlay = { link ->
                        showLinks = false
                        onPlay(link.id)
                    },
                )
            }

            if (writing) {
                Row(
                    modifier = Modifier.padding(top = 8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    CircularProgressIndicator(modifier = Modifier.size(16.dp), strokeWidth = 2.dp)
                    Spacer(Modifier.width(8.dp))
                    Text(
                        text = "正在提交…",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }

            writeError?.let { error ->
                Text(
                    text = error,
                    color = MaterialTheme.colorScheme.error,
                    style = MaterialTheme.typography.bodySmall,
                    modifier = Modifier.padding(top = 8.dp),
                )
            }

            notice?.let { message ->
                val containerColor = if (noticeIsError) {
                    MaterialTheme.colorScheme.errorContainer
                } else {
                    MaterialTheme.colorScheme.secondaryContainer
                }
                val contentColor = if (noticeIsError) {
                    MaterialTheme.colorScheme.onErrorContainer
                } else {
                    MaterialTheme.colorScheme.onSecondaryContainer
                }
                Surface(
                    color = containerColor,
                    contentColor = contentColor,
                    shape = RoundedCornerShape(10.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(top = 8.dp),
                ) {
                    Text(
                        text = message,
                        style = MaterialTheme.typography.bodySmall,
                        modifier = Modifier.padding(12.dp),
                    )
                }
            }

            Spacer(Modifier.height(16.dp))
            HorizontalDivider()
            Spacer(Modifier.height(12.dp))
            Text("简介", style = MaterialTheme.typography.titleMedium)
            Spacer(Modifier.height(6.dp))
            when {
                loading && detail.summary.isBlank() -> Row(verticalAlignment = Alignment.CenterVertically) {
                    CircularProgressIndicator(modifier = Modifier.size(18.dp), strokeWidth = 2.dp)
                    Spacer(Modifier.width(8.dp))
                    Text(
                        text = "正在加载简介…",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                detail.summary.isBlank() && detailError != null -> Column {
                    Text(
                        text = "简介加载失败：$detailError",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                    TextButton(onClick = onRetry) { Text("重试") }
                }
                detail.summary.isBlank() -> Text(
                    text = "暂无简介",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                else -> {
                    Text(
                        text = detail.summary.trim(),
                        style = MaterialTheme.typography.bodyMedium,
                        lineHeight = 22.sp,
                    )
                    if (detailError != null) {
                        Text(
                            text = "刷新简介失败：$detailError",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.error,
                            modifier = Modifier.padding(top = 6.dp),
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun InfoBanner(text: String) {
    Surface(
        color = MaterialTheme.colorScheme.secondaryContainer,
        contentColor = MaterialTheme.colorScheme.onSecondaryContainer,
        shape = MaterialTheme.shapes.medium,
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 4.dp),
    ) {
        Text(
            text = text,
            style = MaterialTheme.typography.bodySmall,
            modifier = Modifier.padding(12.dp),
        )
    }
}

@Composable
private fun ErrorBanner(error: String, onRetry: () -> Unit) {
    Surface(
        color = MaterialTheme.colorScheme.errorContainer,
        contentColor = MaterialTheme.colorScheme.onErrorContainer,
        shape = MaterialTheme.shapes.medium,
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 4.dp),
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
            TextButton(onClick = onRetry) { Text("重试") }
        }
    }
}

@Composable
private fun CenteredProgress() {
    Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
        CircularProgressIndicator()
    }
}

@Composable
private fun DiscoverEmptyHint(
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

private fun statusLabel(status: String): String = when (status.lowercase()) {
    "upcoming" -> "即将播出"
    "airing" -> "连载中"
    "finished" -> "已完结"
    else -> ""
}

private fun seasonLabel(season: String): String = when (season.uppercase()) {
    "WINTER" -> "冬季"
    "SPRING" -> "春季"
    "SUMMER" -> "夏季"
    "FALL" -> "秋季"
    else -> season
}

private fun seasonText(year: Int, season: String): String {
    val label = seasonLabel(season)
    return when {
        year > 0 && label.isNotBlank() -> "$year 年 · $label"
        year > 0 -> "$year 年"
        else -> label
    }
}

private fun maxYear(): Int = Calendar.getInstance().get(Calendar.YEAR) + 1