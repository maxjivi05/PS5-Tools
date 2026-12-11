package dev.ps5tools.remote.data

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext

data class LocalLink(val ip: String, val prefix: Int)

class LanScanner(context: Context) {
    private val connectivity = context.applicationContext.getSystemService(ConnectivityManager::class.java)

    fun localLink(): LocalLink? {
        val cm = connectivity ?: return null
        val network = cm.activeNetwork ?: return null
        val caps = cm.getNetworkCapabilities(network) ?: return null
        val local = caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)
        if (!local) return null
        val props = cm.getLinkProperties(network) ?: return null
        val addr = props.linkAddresses.firstOrNull { it.address is Inet4Address && !it.address.isLoopbackAddress } ?: return null
        return LocalLink(addr.address.hostAddress ?: return null, addr.prefixLength)
    }

    suspend fun scan(link: LocalLink, bundled: String?, onFound: (LanConsole) -> Unit) = coroutineScope {
        val gate = Semaphore(PARALLEL)
        launch(Dispatchers.IO) { discover(link, onFound) }
        for (ip in Subnet.hosts(link.ip, link.prefix)) {
            launch(Dispatchers.IO) {
                gate.withPermit {
                    val info = async { if (reachable(ip, DEFAULT_HTTP_PORT)) ConsoleProbe.discover(ip, DEFAULT_HTTP_PORT, PROBE_MS) else null }
                    val pldmgr = async { if (reachable(ip, PayloadManager.PORT)) PayloadManager.probe(ip) else null }
                    val running = info.await()
                    val manager = pldmgr.await()
                    val loader = running == null && manager == null && reachable(ip, Loader.PORT)
                    LanConsole.probed(ip, loader, running, bundled, manager)?.let(onFound)
                }
            }
        }
    }

    private suspend fun discover(link: LocalLink, onFound: (LanConsole) -> Unit) = withContext(Dispatchers.IO) {
        val targets = listOfNotNull(Subnet.broadcast(link.ip, link.prefix), "255.255.255.255").distinct()
        try {
            DatagramSocket().use { socket ->
                socket.broadcast = true
                socket.soTimeout = RECEIVE_MS
                repeat(DDP_ROUNDS) {
                    for (t in targets) {
                        try {
                            socket.send(DatagramPacket(Ddp.request, Ddp.request.size, InetAddress.getByName(t), Ddp.PORT))
                        } catch (_: IOException) {
                        }
                    }
                    val end = System.currentTimeMillis() + ROUND_MS
                    val buf = ByteArray(2048)
                    while (System.currentTimeMillis() < end) {
                        ensureActive()
                        val packet = DatagramPacket(buf, buf.size)
                        try {
                            socket.receive(packet)
                        } catch (_: SocketTimeoutException) {
                            continue
                        }
                        val reply = Ddp.parse(String(packet.data, 0, packet.length, Charsets.UTF_8)) ?: continue
                        val ip = packet.address.hostAddress ?: continue
                        onFound(LanConsole(ip, name = reply.name))
                    }
                }
            }
        } catch (_: IOException) {
        }
    }

    private fun reachable(ip: String, port: Int): Boolean = try {
        Socket().use { it.connect(InetSocketAddress(ip, port), CONNECT_MS) }
        true
    } catch (_: IOException) {
        false
    }

    private companion object {
        const val PARALLEL = 48
        const val CONNECT_MS = 500
        const val PROBE_MS = 2_000
        const val RECEIVE_MS = 250
        const val ROUND_MS = 1_200L
        const val DDP_ROUNDS = 2
    }
}
