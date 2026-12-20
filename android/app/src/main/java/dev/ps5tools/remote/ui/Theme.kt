package dev.ps5tools.remote.ui

import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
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
    primary = Color(0xFF8CC1FF),
    onPrimary = Color(0xFF00315F),
    primaryContainer = Color(0xFF0050A0),
    onPrimaryContainer = Color(0xFFD5E3FF),
    secondary = Color(0xFFBAC7E3),
    onSecondary = Color(0xFF243048),
    secondaryContainer = Color(0xFF1E2A47),
    onSecondaryContainer = Color(0xFFD6E2FF),
    tertiary = Color(0xFF7FD8FF),
    onTertiary = Color(0xFF003547),
    background = Color(0xFF070B1C),
    onBackground = Color(0xFFE2E5F3),
    surface = Color(0xFF070B1C),
    onSurface = Color(0xFFE2E5F3),
    surfaceVariant = Color(0xFF242B44),
    onSurfaceVariant = Color(0xFFC1C7DB),
    surfaceContainerLowest = Color(0xFF040712),
    surfaceContainerLow = Color(0xFF0C1124),
    surfaceContainer = Color(0xFF10162B),
    surfaceContainerHigh = Color(0xFF161D36),
    surfaceContainerHighest = Color(0xFF1E2641),
    surfaceBright = Color(0xFF2A3150),
    surfaceDim = Color(0xFF070B1C),
    outline = Color(0xFF8B91A7),
    outlineVariant = Color(0xFF3F465E),
    inverseSurface = Color(0xFFE2E5F3),
    inverseOnSurface = Color(0xFF1B2033),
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
fun RemoteTheme(content: @Composable () -> Unit) {
    val dark = isSystemInDarkTheme()
    val context = LocalContext.current
    val scheme = when {
        Build.VERSION.SDK_INT >= Build.VERSION_CODES.S -> if (dark) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
        dark -> BrandDark
        else -> BrandLight
    }
    CompositionLocalProvider(LocalStatusColors provides if (dark) DarkStatus else LightStatus) {
        MaterialTheme(colorScheme = scheme, shapes = BrandShapes, content = content)
    }
}
