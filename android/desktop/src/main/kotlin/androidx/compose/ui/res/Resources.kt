package androidx.compose.ui.res

import androidx.annotation.ColorRes
import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.runtime.remember
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.rememberVectorPainter
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Density
import dev.ps5tools.remote.desktop.Resources
import java.io.StringReader
import org.xml.sax.InputSource

@Composable
@ReadOnlyComposable
fun stringResource(@StringRes id: Int): String = Resources.text(id)

@Composable
@ReadOnlyComposable
fun stringResource(@StringRes id: Int, vararg args: Any): String = Resources.text(id, *args)

@Composable
@ReadOnlyComposable
fun colorResource(@ColorRes id: Int): Color = Color(Resources.color(id))

@Composable
fun painterResource(@DrawableRes id: Int): Painter {
    val density = LocalDensity.current
    return rememberVectorPainter(remember(id, density) { vector(id, density) })
}

@Suppress("DEPRECATION")
internal fun vector(@DrawableRes id: Int, density: Density): ImageVector = loadXmlImageVector(InputSource(StringReader(Resources.drawable(id))), density)
