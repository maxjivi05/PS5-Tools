package dev.ps5tools.remote.desktop

import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.painter.BitmapPainter
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.graphics.toComposeImageBitmap
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.WindowPosition
import androidx.compose.ui.window.application
import androidx.compose.ui.window.Window
import androidx.compose.ui.window.rememberWindowState
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.PayloadBundle
import dev.ps5tools.remote.play.FramePilot
import dev.ps5tools.remote.ui.AboutScreen
import dev.ps5tools.remote.ui.ConsoleHome
import dev.ps5tools.remote.ui.HomeScreen
import dev.ps5tools.remote.ui.RemoteTheme
import java.awt.GraphicsEnvironment
import kotlin.system.exitProcess
import kotlinx.coroutines.runBlocking
import org.jetbrains.skia.Image

fun main(args: Array<String>) {
    Host.prepare()
    val store = SettingsFile(SettingsFile.path(System::getenv))
    if (args.isNotEmpty()) exitProcess(runBlocking { CommandLine(store, ::println, ::readlnOrNull).run(args.toList()) })
    if (GraphicsEnvironment.isHeadless()) exitProcess(runBlocking { CommandLine(store, ::println, ::readlnOrNull).run(listOf(CommandLine.HELP)) })
    window(store)
}

suspend fun loadPayload(): PayloadBundle? = PayloadBundle.load(Resources::open)

private fun window(store: SettingsFile) = application {
    val icon = remember { BitmapPainter(Image.makeFromEncoded(Resources.open("icon.png").use { it.readBytes() }).toComposeImageBitmap()) }
    val scope = rememberCoroutineScope()
    val home = remember { ConsoleHome(scope, store, DesktopNetwork::localLink, DesktopNetwork.changes, ::FramePilot, ::loadPayload) }
    val state = rememberWindowState(size = DpSize(520.dp, 760.dp), position = WindowPosition.PlatformDefault)
    Window(onCloseRequest = ::exitApplication, state = state, title = Resources.text(R.string.app_name), icon = icon) {
        var about by remember { mutableStateOf(false) }
        var disc by remember { mutableStateOf(false) }
        var games by remember { mutableStateOf(false) }
        val links = remember { GameLinks(scope, store).apply { start() } }
        val open: (String) -> Unit = { id -> home.consoles.value.firstOrNull { it.id == id }?.let { c -> c.lanIp?.let { Browser.open("http://$it:${c.httpPort}") } } }
        val discTool = remember { DiscTool.bundled() }
        RemoteTheme(dark = true) {
            val back = MaterialTheme.colorScheme.background
            LaunchedEffect(window) { window.background = java.awt.Color(back.toArgb()) }
            Surface(color = MaterialTheme.colorScheme.surface) {
                if (about) {
                    AboutScreen(DesktopCredits.all, onBack = { about = false })
                } else if (disc && discTool != null) {
                    val first = remember { (home.rows.value.map { it.console.ip } + home.consoles.value.mapNotNull { it.lanIp }).firstOrNull() }
                    DiscScreen(discTool, first, onBack = { disc = false })
                } else if (games) {
                    GamesScreen(links, onOpen = open, onBack = { games = false })
                } else {
                    HomeScreen(
                        home = home,
                        onOpen = open,
                        onLink = Browser::open,
                        onAbout = { about = true },
                        optionsButton = true,
                        menuExtra = { close ->
                            DropdownMenuItem(text = { Text(Resources.text(R.string.game_folders)) }, onClick = {
                                close()
                                games = true
                            })
                            if (discTool != null) {
                                DropdownMenuItem(text = { Text(DiscTexts.current.text("discfix.title")) }, onClick = {
                                    close()
                                    disc = true
                                })
                            }
                        },
                    )
                }
            }
        }
    }
}
