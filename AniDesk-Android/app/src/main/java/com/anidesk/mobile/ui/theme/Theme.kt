package com.anidesk.mobile.ui.theme

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

private val LightColors = lightColorScheme(
    primary = Color(0xFFB03A5B),
    onPrimary = Color.White,
    primaryContainer = Color(0xFFFFD9E1),
    onPrimaryContainer = Color(0xFF3F0018),
    secondary = Color(0xFF75565E),
    secondaryContainer = Color(0xFFFFD9E1),
    background = Color(0xFFFFF8F8),
    surface = Color(0xFFFFF8F8),
)

private val DarkColors = darkColorScheme(
    primary = Color(0xFFFFB1C3),
    onPrimary = Color(0xFF65002A),
    primaryContainer = Color(0xFF8C1D40),
    onPrimaryContainer = Color(0xFFFFD9E1),
    secondary = Color(0xFFE4BDC4),
    background = Color(0xFF1A1113),
    surface = Color(0xFF1A1113),
)

@Composable
fun AniDeskTheme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    content: @Composable () -> Unit,
) {
    MaterialTheme(
        colorScheme = if (darkTheme) DarkColors else LightColors,
        content = content,
    )
}