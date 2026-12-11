package dev.ps5tools.remote.data

import org.junit.Assert.assertEquals
import org.junit.Test

class RemotePlayTest {
    @Test
    fun consoleAndPairingErrorsMapToFailures() {
        assertEquals(PairFailure.NO_ACCOUNT, RemotePlay.failureOf("error.rp_no_account"))
        assertEquals(PairFailure.IN_USE, RemotePlay.failureOf("error.rp_in_use"))
        assertEquals(PairFailure.IN_USE, RemotePlay.failureOf("80108b10"))
        assertEquals(PairFailure.WRONG_PIN, RemotePlay.failureOf("80108b09"))
        assertEquals(PairFailure.UNAVAILABLE, RemotePlay.failureOf("80108b03"))
        assertEquals(PairFailure.REFUSED, RemotePlay.failureOf(""))
    }

    @Test
    fun powerFollowsDiscoveryStatus() {
        assertEquals(Power.UNREACHABLE, RemotePlay.power(null))
        assertEquals(Power.AWAKE, RemotePlay.power(Ddp.parse("HTTP/1.1 200 Ok\nhost-type:PS5\nhost-name:A\n")))
        assertEquals(Power.REST, RemotePlay.power(Ddp.parse("HTTP/1.1 620 Server Standby\nhost-type:PS5\nhost-name:A\n")))
    }
}
