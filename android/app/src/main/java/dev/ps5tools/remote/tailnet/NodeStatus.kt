package dev.ps5tools.remote.tailnet

import java.nio.BufferUnderflowException
import java.nio.ByteBuffer
import java.nio.ByteOrder

enum class NodeState {
    STOPPED,
    CONNECTING,
    NEEDS_LOGIN,
    WAIT_APPROVAL,
    RUNNING,
    PAUSED,
    BACKOFF,
    SIGNED_OUT;

    companion object {
        fun of(code: Int): NodeState = entries.getOrElse(code) { STOPPED }
    }
}

data class Peer(val name: String, val ip: String, val online: Boolean)

data class NodeStatus(
    val state: NodeState = NodeState.STOPPED,
    val selfIp: String = "",
    val selfName: String = "",
    val loginUrl: String = "",
    val peers: List<Peer> = emptyList(),
)

object TailnetCodes {
    const val OK = 0
    const val E_IO = -1
    const val E_TIMEOUT = -3
    const val E_TLS = -7
    const val E_HTTP = -8
    const val E_AUTH = -9
    const val E_STATE = -12
    const val E_DNS = -13
    const val E_SIGNED_OUT = -14

    const val EV_STATE = 1
    const val EV_LOGIN_URL = 2
    const val EV_NETMAP = 3
    const val EV_ERROR = 5
    const val EV_NET_DOWN = 8
    const val EV_NET_UP = 9

    const val PROTO_TCP = 6
    const val PROTO_UDP = 17
}

object Ipv4 {
    fun format(hostOrder: Int): String {
        if (hostOrder == 0) return ""
        return listOf(24, 16, 8, 0).joinToString(".") { ((hostOrder ushr it) and 0xff).toString() }
    }

    fun parse(text: String): Int? {
        val parts = text.trim().split('.')
        if (parts.size != 4) return null
        var out = 0
        for (p in parts) {
            if (p.isEmpty() || p.length > 3 || !p.all { it in '0'..'9' }) return null
            val v = p.toInt()
            if (v > 255) return null
            out = (out shl 8) or v
        }
        return out
    }

    fun isLiteral(text: String): Boolean = parse(text) != null
}

object StatusCodec {
    fun decode(bytes: ByteArray?): NodeStatus? {
        if (bytes == null) return null
        return try {
            val b = ByteBuffer.wrap(bytes).order(ByteOrder.BIG_ENDIAN)
            val state = NodeState.of(b.int)
            val selfIp = Ipv4.format(b.int)
            val selfName = text(b)
            val loginUrl = text(b)
            val count = b.int
            if (count < 0) return null
            val peers = ArrayList<Peer>(count.coerceAtMost(256))
            repeat(count) {
                val ip = Ipv4.format(b.int)
                val online = b.get().toInt() != 0
                val name = text(b)
                if (ip.isNotEmpty()) peers += Peer(displayName(name, ip), ip, online)
            }
            NodeStatus(state, selfIp, displayName(selfName, selfIp), loginUrl, peers)
        } catch (_: BufferUnderflowException) {
            null
        }
    }

    private fun text(b: ByteBuffer): String {
        val n = b.short.toInt() and 0xffff
        val raw = ByteArray(n)
        b.get(raw)
        return String(raw, Charsets.UTF_8)
    }

    private fun displayName(name: String, ip: String): String {
        val short = name.trimEnd('.').substringBefore('.')
        return short.ifEmpty { ip }
    }
}
