package dev.ps5tools.remote.tailnet

import dev.ps5tools.remote.data.Discover
import java.io.ByteArrayOutputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import kotlin.concurrent.thread
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ServiceTunnelTest {
    @Test
    fun requestAsksForThePortWithTheCsrfHeader() {
        val r = ServiceTunnel.request(41000, 9180, "ps5t_session=abc")
        assertTrue(r.startsWith("GET /api/tunnel?port=9180 HTTP/1.1\r\n"))
        assertTrue(r.contains("Host: 127.0.0.1:41000\r\n"))
        assertTrue(r.contains("X-PS5T: 1\r\n"))
        assertTrue(r.contains("Cookie: ps5t_session=abc\r\n"))
        assertTrue(r.endsWith("\r\n\r\n"))
    }

    @Test
    fun cookieWithLineBreaksIsDropped() {
        assertFalse(ServiceTunnel.request(1, 2, "a=b\r\nX-Evil: 1").contains("Cookie"))
    }

    @Test
    fun onlySwitchingProtocolsCounts() {
        assertTrue(ServiceTunnel.switched("HTTP/1.1 101 Switching Protocols\r\nUpgrade: ps5t-tunnel\r\n\r\n"))
        assertFalse(ServiceTunnel.switched("HTTP/1.1 404 Not Found\r\n\r\n"))
        assertFalse(ServiceTunnel.switched("HTTP/1.1 1010 x\r\n\r\n"))
        assertFalse(ServiceTunnel.switched(null))
    }

    @Test
    fun discoveryReadsTheTunnelFlag() {
        val on = Discover.parse("""{"app":"ps5-tools","tunnel":true,"services":[{"id":"port-9180","name":"","port":9180,"available":true,"tailnet":false}]}""")
        assertNotNull(on)
        assertTrue(on!!.tunnel)
        assertEquals(listOf(9180), on.webServices.map { it.port })
        assertFalse(Discover.parse("""{"app":"ps5-tools"}""")!!.tunnel)
    }

    @Test
    fun bytesFlowBothWaysThroughTheTunnel() {
        val console = ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))
        val asked = StringBuilder()
        val fake = thread {
            console.accept().use { s ->
                val input = s.getInputStream()
                val head = ByteArrayOutputStream()
                while (!head.toString().endsWith("\r\n\r\n")) head.write(input.read())
                asked.append(head.toString())
                val out = s.getOutputStream()
                out.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: ps5t-tunnel\r\n\r\n".toByteArray())
                val buf = ByteArray(5)
                var got = 0
                while (got < 5) got += input.read(buf, got, 5 - got)
                out.write("echo:".toByteArray() + buf)
                out.flush()
            }
        }
        val busy = ServerSocket(0, 1, InetAddress.getByName("127.0.0.1"))
        val tunnel = ServiceTunnel.open(console.localPort, busy.localPort, "http://127.0.0.1:${console.localPort}/")
        assertNotNull(tunnel)
        assertTrue(tunnel!!.localPort != busy.localPort)
        Socket().use { c ->
            c.connect(InetSocketAddress("127.0.0.1", tunnel.localPort), 2000)
            c.soTimeout = 5000
            c.getOutputStream().write("hello".toByteArray())
            val reply = ByteArray(10)
            var got = 0
            while (got < 10) {
                val n = c.getInputStream().read(reply, got, 10 - got)
                if (n < 0) break
                got += n
            }
            assertEquals("echo:hello", String(reply, 0, got))
        }
        fake.join(5000)
        assertTrue(asked.startsWith("GET /api/tunnel?port=${busy.localPort} HTTP/1.1\r\n"))
        tunnel.close()
        busy.close()
        console.close()
    }
}
