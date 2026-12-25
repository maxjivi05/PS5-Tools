package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.LocalLink
import java.io.IOException
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOn
import kotlinx.coroutines.flow.map

data class Address(val device: String, val link: LocalLink)

object DesktopNetwork {
    private val VIRTUAL = Regex("""^(docker|br-|veth|virbr|vmnet|vboxnet|lxc|lxd|podman|cni|tun|tap|wg|tailscale|zt).*""")
    private val VIRTUAL_WINDOWS = Regex(""".*(VirtualBox|VMware|WireGuard|Tailscale|ZeroTier|TAP-|Wintun|Wi-Fi Direct|Bluetooth).*""", RegexOption.IGNORE_CASE)
    private val SWITCH_WINDOWS = Regex(""".*Hyper-V.*""", RegexOption.IGNORE_CASE)
    private const val WATCH_MS = 5_000L

    fun choose(addresses: List<Address>, routed: String?): LocalLink? {
        val local = addresses.filterNot { VIRTUAL.matches(it.device) || VIRTUAL_WINDOWS.matches(it.device) || (SWITCH_WINDOWS.matches(it.device) && it.link.ip != routed) }
        return (local.firstOrNull { it.link.ip == routed } ?: local.firstOrNull())?.link
    }

    fun localLink(): LocalLink? = try {
        val addresses = NetworkInterface.getNetworkInterfaces().asSequence()
            .filter { it.isUp && !it.isLoopback && !it.isPointToPoint }
            .flatMap { device ->
                device.interfaceAddresses.filter { it.address is Inet4Address && !it.address.isLinkLocalAddress }
                    .map { Address(if (Host.windows) device.displayName.orEmpty() else device.name, LocalLink(it.address.hostAddress, it.networkPrefixLength.toInt())) }
            }.toList()
        choose(addresses, routed())
    } catch (_: IOException) {
        null
    }

    private fun routed(): String? = try {
        DatagramSocket().use {
            it.connect(InetSocketAddress(InetAddress.getByAddress(byteArrayOf(192.toByte(), 0, 2, 1)), 9))
            it.localAddress.hostAddress
        }
    } catch (_: IOException) {
        null
    } catch (_: java.io.UncheckedIOException) {
        null
    }

    val changes: Flow<Unit> = flow {
        while (true) {
            emit(localLink())
            delay(WATCH_MS)
        }
    }.distinctUntilChanged().drop(1).map { }.flowOn(Dispatchers.IO)
}
