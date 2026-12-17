package com.anidesk.mobile.ui.components

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.painter.ColorPainter
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import coil.request.ImageRequest
import com.anidesk.mobile.data.ApiClient

/** 列表 / 详情卡片用的封面缩略图，走 ani-sync 的 /api/thumbs/{anime_id}?s={size}。 */
@Composable
fun ThumbImage(
    serverUrl: String,
    animeId: String,
    title: String,
    size: Int = 200,
    modifier: Modifier = Modifier,
) {
    val context = LocalContext.current
    val placeholder = ColorPainter(MaterialTheme.colorScheme.surfaceVariant)
    Box(
        modifier = modifier
            .aspectRatio(16f / 9f)
            .clip(RoundedCornerShape(8.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant),
    ) {
        AsyncImage(
            model = ImageRequest.Builder(context)
                .data(ApiClient.thumbUrl(serverUrl, animeId, size))
                .crossfade(true)
                .build(),
            contentDescription = title,
            modifier = Modifier.matchParentSize(),
            contentScale = ContentScale.Crop,
            placeholder = placeholder,
            error = placeholder,
        )
    }
}