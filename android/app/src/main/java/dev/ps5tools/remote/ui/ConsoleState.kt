package dev.ps5tools.remote.ui

import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ORBIT_SERVICE
import java.net.URI

object ConsoleState {
    const val REROUTE_AFTER = 2
    private const val BACKOFF_FIRST_MS = 2_000L
    private const val BACKOFF_MAX_MS = 30_000L

    fun backoffMs(attempt: Int): Long {
        val shift = attempt.coerceIn(0, 5)
        return (BACKOFF_FIRST_MS shl shift).coerceAtMost(BACKOFF_MAX_MS)
    }

    fun shouldReroute(failures: Int, forced: Boolean): Boolean = forced || failures >= REROUTE_AFTER

    fun sameServices(a: List<ConsoleTab>, b: List<ConsoleTab>): Boolean =
        a.map { listOf(it.id, it.port, it.name, it.path, it.direct) } == b.map { listOf(it.id, it.port, it.name, it.path, it.direct) }

    fun gonePorts(old: List<ConsoleTab>, new: List<ConsoleTab>): Set<Int> {
        val kept = new.associateBy { it.id }
        return old.filter { t -> kept[t.id]?.let { it.port == t.port && it.direct == t.direct } != true }.map { it.port }.toSet() -
            new.map { it.port }.toSet()
    }

    fun withServices(ui: ConsoleUi, services: List<ConsoleTab>): ConsoleUi {
        val next = listOf(ConsoleTab.PS5TOOLS) + services
        val byId = next.associateBy { it.id }
        fun keeps(tab: ConsoleTab): Boolean {
            val now = byId[tab.id] ?: return false
            if (tab.id == ConsoleTab.PS5TOOLS.id || tab.id == ORBIT_SERVICE) return true
            return now.port == tab.port && now.path == tab.path && now.direct == tab.direct
        }
        val selected = byId[ui.tab.id]
        val gone = selected == null
        return ui.copy(
            services = services,
            pages = ui.pages.filterKeys(::keeps),
            failed = ui.failed.filterTo(LinkedHashSet(), ::keeps),
            tab = selected ?: ConsoleTab.PS5TOOLS,
            message = if (gone) null else ui.message,
        )
    }

    fun retarget(ui: ConsoleUi, urls: Map<ConsoleTab, String?>): ConsoleUi {
        val pages = LinkedHashMap<ConsoleTab, Page>()
        for ((tab, page) in ui.pages) {
            val url = urls[tab] ?: if (tab in urls) null else page.url
            if (url == null) continue
            pages[tab] = when {
                tab in ui.failed -> Page(url, page.nonce + 1)
                url != page.url -> Page(url, page.nonce)
                else -> page
            }
        }
        val lostCurrent = ui.tab in ui.pages && ui.tab !in pages
        return ui.copy(
            pages = pages,
            failed = emptySet(),
            message = if (lostCurrent) R.string.error_offline else ui.message,
        )
    }

    fun tabForLink(host: String?, port: Int, ui: ConsoleUi, hosts: Set<String>, homePort: Int, orbitPort: Int): ConsoleTab? {
        if (host.isNullOrBlank()) return null
        ui.pages.entries.firstOrNull { (_, page) -> hostPort(page.url) == host to port }?.let { return it.key }
        if (host !in hosts) return null
        return ui.tabs.firstOrNull { t ->
            when (t.id) {
                ConsoleTab.PS5TOOLS.id -> port == homePort
                ORBIT_SERVICE -> port == orbitPort || port == t.port
                else -> t.port == port
            }
        }
    }

    private fun hostPort(url: String): Pair<String, Int>? = try {
        val uri = URI(url)
        val host = uri.host ?: return null
        host to (if (uri.port == -1) DEFAULT_PORT else uri.port)
    } catch (_: Exception) {
        null
    }

    const val DEFAULT_PORT = 80
}
