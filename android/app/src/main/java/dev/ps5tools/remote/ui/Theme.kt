package dev.ps5tools.remote.ui

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp

@Immutable
data class StatusColors(val local: Color, val internet: Color, val setup: Color, val rest: Color)

private val DarkStatus = StatusColors(
    local = Color(0xFF3DDC97),
    internet = Color(0xFF7CB6FF),
    setup = Color(0xFFFFC857),
    rest = Color(0xFFB79CFF),
)

private val LightStatus = StatusColors(
    local = Color(0xFF00875A),
    internet = Color(0xFF1A62C7),
    setup = Color(0xFF9A6100),
    rest = Color(0xFF6A4BC4),
)

val LocalStatusColors = staticCompositionLocalOf { DarkStatus }

private val BrandDark = darkColorScheme(
    primary = Color(0xFF1A9FFF),
    onPrimary = Color(0xFF03111F),
    primaryContainer = Color(0xFF0B3A5E),
    onPrimaryContainer = Color(0xFFD3E9FF),
    secondary = Color(0xFF9AA3AF),
    onSecondary = Color(0xFF121417),
    secondaryContainer = Color(0xFF10273A),
    onSecondaryContainer = Color(0xFFCFE6FF),
    tertiary = Color(0xFF4CD37F),
    onTertiary = Color(0xFF00210F),
    error = Color(0xFFFF8A80),
    background = Color(0xFF0A0B0D),
    onBackground = Color(0xFFF2F4F7),
    surface = Color(0xFF0A0B0D),
    onSurface = Color(0xFFF2F4F7),
    surfaceVariant = Color(0xFF1A1D22),
    onSurfaceVariant = Color(0xFF9AA3AF),
    surfaceContainerLowest = Color(0xFF060708),
    surfaceContainerLow = Color(0xFF0F1114),
    surfaceContainer = Color(0xFF121417),
    surfaceContainerHigh = Color(0xFF1A1D22),
    surfaceContainerHighest = Color(0xFF22262D),
    surfaceBright = Color(0xFF2A2F37),
    surfaceDim = Color(0xFF0A0B0D),
    outline = Color(0xFF343A43),
    outlineVariant = Color(0xFF262A31),
    inverseSurface = Color(0xFFF2F4F7),
    inverseOnSurface = Color(0xFF121417),
    inversePrimary = Color(0xFF0062C4),
)

private val BrandLight = lightColorScheme(
    primary = Color(0xFF0062C4),
    onPrimary = Color(0xFFFFFFFF),
    primaryContainer = Color(0xFFD5E3FF),
    onPrimaryContainer = Color(0xFF001B3E),
    secondary = Color(0xFF545F78),
    onSecondary = Color(0xFFFFFFFF),
    secondaryContainer = Color(0xFFD8E2FF),
    onSecondaryContainer = Color(0xFF111C32),
    tertiary = Color(0xFF00658A),
    onTertiary = Color(0xFFFFFFFF),
    background = Color(0xFFF8F9FF),
    onBackground = Color(0xFF181C25),
    surface = Color(0xFFF8F9FF),
    onSurface = Color(0xFF181C25),
    surfaceVariant = Color(0xFFDFE2EF),
    onSurfaceVariant = Color(0xFF434753),
    surfaceContainerLowest = Color(0xFFFFFFFF),
    surfaceContainerLow = Color(0xFFF2F3FB),
    surfaceContainer = Color(0xFFECEDF6),
    surfaceContainerHigh = Color(0xFFE6E8F1),
    surfaceContainerHighest = Color(0xFFE0E2EB),
    surfaceBright = Color(0xFFF8F9FF),
    surfaceDim = Color(0xFFD8D9E2),
    outline = Color(0xFF737785),
    outlineVariant = Color(0xFFC3C6D4),
    inverseSurface = Color(0xFF2D3039),
    inverseOnSurface = Color(0xFFEFF0FA),
    inversePrimary = Color(0xFF8CC1FF),
)

private val BrandShapes = Shapes(large = RoundedCornerShape(20.dp), extraLarge = RoundedCornerShape(28.dp))

@Composable
fun RemoteTheme(dark: Boolean = isSystemInDarkTheme(), content: @Composable () -> Unit) {
    val scheme = if (dark) BrandDark else BrandLight
    CompositionLocalProvider(LocalStatusColors provides if (dark) DarkStatus else LightStatus) {
        MaterialTheme(colorScheme = scheme, shapes = BrandShapes, content = content)
    }
}
