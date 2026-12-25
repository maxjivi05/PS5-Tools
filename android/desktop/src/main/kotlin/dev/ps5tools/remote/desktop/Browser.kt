package dev.ps5tools.remote.desktop

import java.awt.Desktop
import java.io.IOException
import java.net.URI

object Browser {
    fun open(url: String) {
        if (Host.windows) return fallback(url)
        try {
            ProcessBuilder("xdg-open", url).redirectErrorStream(true).redirectOutput(ProcessBuilder.Redirect.DISCARD).start()
        } catch (_: IOException) {
            fallback(url)
        }
    }

    private fun fallback(url: String) {
        try {
            if (Desktop.isDesktopSupported() && Desktop.getDesktop().isSupported(Desktop.Action.BROWSE)) Desktop.getDesktop().browse(URI(url))
        } catch (_: IOException) {
            return
        }
    }
}
