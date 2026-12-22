package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.LocalLink
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class DesktopNetworkTest {
    private val wifi = Address("wlan0", LocalLink("192.0.2.5", 24))
    private val cable = Address("enp3s0", LocalLink("198.51.100.5", 24))
    private val docker = Address("docker0", LocalLink("172.17.0.1", 16))
    private val tailnet = Address("tailscale0", LocalLink("100.64.0.1", 32))

    @Test
    fun prefersTheRoutedDevice() {
        assertEquals(cable.link, DesktopNetwork.choose(listOf(wifi, cable), "198.51.100.5"))
    }

    @Test
    fun skipsContainersAndTunnels() {
        assertEquals(wifi.link, DesktopNetwork.choose(listOf(docker, tailnet, wifi), "100.64.0.1"))
        assertNull(DesktopNetwork.choose(listOf(docker, tailnet), "172.17.0.1"))
    }
}
