package dev.ps5tools.remote.desktop

object Host {
    val windows: Boolean = System.getProperty("os.name").startsWith("Windows")

    fun prepare() {
        if (windows) listOf("avutil-59", "avcodec-61").forEach(System::loadLibrary)
    }
}
