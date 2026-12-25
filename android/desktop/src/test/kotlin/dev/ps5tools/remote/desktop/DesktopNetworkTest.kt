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

    @Test
    fun usesAHyperVDeviceOnlyWhenItCarriesTheNetwork() {
        val shared = Address("Hyper-V Virtual Ethernet Adapter", LocalLink("192.0.2.7", 24))
        val inner = Address("Hyper-V Virtual Ethernet Adapter #2", LocalLink("172.20.0.1", 20))
        val tunnel = Address("WireGuard Tunnel", LocalLink("100.64.0.2", 32))
        assertEquals(shared.link, DesktopNetwork.choose(listOf(inner, shared), "192.0.2.7"))
        assertEquals(wifi.link, DesktopNetwork.choose(listOf(inner, tunnel, wifi), "100.64.0.2"))
        assertNull(DesktopNetwork.choose(listOf(inner), "192.0.2.7"))
    }
}
