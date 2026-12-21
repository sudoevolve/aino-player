package com.aino.player.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

val AinoAccent = Color(0xFF31B6FF)
val AinoAccentDark = Color(0xFF0A84FF)

private val DarkColors = darkColorScheme(
    primary = AinoAccent,
    onPrimary = Color(0xFF001E30),
    primaryContainer = Color(0xFF004B73),
    onPrimaryContainer = Color(0xFFD0E9FF),
    secondary = Color(0xFF8EC5E8),
    background = Color(0xFF0F1115),
    surface = Color(0xFF161A20),
    surfaceVariant = Color(0xFF1F242D),
    onBackground = Color(0xFFF2F4F8),
    onSurface = Color(0xFFF2F4F8),
    onSurfaceVariant = Color(0xFF9BA3B0),
    outline = Color(0xFF2D3440),
    error = Color(0xFFFF6B6B)
)

private val LightColors = lightColorScheme(
    primary = AinoAccentDark,
    onPrimary = Color.White,
    primaryContainer = Color(0xFFD8EEFF),
    onPrimaryContainer = Color(0xFF003253),
    secondary = Color(0xFF4F6478),
    background = Color(0xFFF6F7FA),
    surface = Color.White,
    surfaceVariant = Color(0xFFECEFF4),
    onBackground = Color(0xFF12161E),
    onSurface = Color(0xFF12161E),
    onSurfaceVariant = Color(0xFF5D6675),
    outline = Color(0xFFD7DCE4),
    error = Color(0xFFD93025)
)

@Composable
fun AinoTheme(darkTheme: Boolean, content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = if (darkTheme) DarkColors else LightColors,
        content = content
    )
}
