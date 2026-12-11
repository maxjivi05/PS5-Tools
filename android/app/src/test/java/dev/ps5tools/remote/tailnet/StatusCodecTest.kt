package dev.ps5tools.remote.tailnet

import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class StatusCodecTest {
    private fun DataOutputStream.text(s: String) {
        val b = s.toByteArray(Charsets.UTF_8)
        writeShort(b.size)
        write(b)
    }

    private fun encode(state: Int, self: Int, name: String, url: String, peers: List<Triple<Int, Boolean, String>>): ByteArray {
        val out = ByteArrayOutputStream()
        DataOutputStream(out).apply {
            writeInt(state)
            writeInt(self)
            text(name)
            text(url)
            writeInt(peers.size)
            for ((ip, online, n) in peers) {
                writeInt(ip)
                writeByte(if (online) 1 else 0)
                text(n)
            }
        }
        return out.toByteArray()
    }

    @Test
    fun decodesStatus() {
        val bytes = encode(
            4,
            0x64400001,
            "phone.tail1234.ts.net.",
            "",
            listOf(Triple(0x64400007, true, "ps5.tail1234.ts.net."), Triple(0x64400008, false, ""), Triple(0, true, "none")),
        )
        val s = StatusCodec.decode(bytes)!!
        assertEquals(NodeState.RUNNING, s.state)
        assertEquals("100.64.0.1", s.selfIp)
        assertEquals("phone", s.selfName)
        assertEquals(listOf(Peer("ps5", "100.64.0.7", true), Peer("100.64.0.8", "100.64.0.8", false)), s.peers)
    }

    @Test
    fun keepsLoginUrl() {
        val s = StatusCodec.decode(encode(2, 0, "", "https://login.tailscale.com/a/abc", emptyList()))!!
        assertEquals(NodeState.NEEDS_LOGIN, s.state)
        assertEquals("https://login.tailscale.com/a/abc", s.loginUrl)
        assertEquals("", s.selfIp)
    }

    @Test
    fun rejectsTruncatedInput() {
        val full = encode(4, 1, "a", "", listOf(Triple(0x64400007, true, "ps5")))
        assertNull(StatusCodec.decode(full.copyOf(full.size - 2)))
        assertNull(StatusCodec.decode(null))
        assertNull(StatusCodec.decode(ByteArray(0)))
    }

    @Test
    fun unknownStateIsStopped() {
        assertEquals(NodeState.STOPPED, NodeState.of(99))
    }

    @Test
    fun formatsAndParsesIpv4() {
        assertEquals("100.64.0.7", Ipv4.format(0x64400007))
        assertEquals("255.255.255.255", Ipv4.format(-1))
        assertEquals(0x64400007, Ipv4.parse("100.64.0.7"))
        assertEquals(-1, Ipv4.parse("255.255.255.255"))
        assertNull(Ipv4.parse("1.2.3"))
        assertNull(Ipv4.parse("1.2.3.04444"))
        assertNull(Ipv4.parse("a.b.c.d"))
    }
}
