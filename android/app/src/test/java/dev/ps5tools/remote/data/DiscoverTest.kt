package dev.ps5tools.remote.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class DiscoverTest {
    @Test
    fun parsesFullAnswer() {
        val info = Discover.parse(
            """{"app":"ps5-tools","version":"1.4.0","name":"Living room","http_port":8090,
               "services":[{"id":"orbit","port":34177,"available":true}],
               "remote":{"enabled":true,"ip":"100.64.0.7"},"extra":1}""",
        )
        assertNotNull(info)
        info!!
        assertEquals("Living room", info.name)
        assertEquals(8090, info.port)
        assertTrue(info.orbitAvailable)
        assertEquals("100.64.0.7", info.remoteIp)
    }

    @Test
    fun payloadManagerService() {
        val on = Discover.parse("""{"app":"ps5-tools","services":[{"id":"orbit","available":false},{"id":"pldmgr","port":8084,"available":true}]}""")!!
        assertTrue(on.pldmgrAvailable)
        assertFalse(on.orbitAvailable)
        val off = Discover.parse("""{"app":"ps5-tools","services":[{"id":"pldmgr","port":8084,"available":false}]}""")!!
        assertFalse(off.pldmgrAvailable)
        assertFalse(Discover.parse("""{"app":"ps5-tools"}""")!!.pldmgrAvailable)
    }

    @Test
    fun webServicesAreRunningPagesOnly() {
        val info = Discover.parse(
            """{"app":"ps5-tools","http_port":8090,"services":[
               {"id":"orbit","name":"Orbit Store","port":34177,"path":"/","available":true},
               {"id":"pldmgr","name":"PS5 Payload Manager (itsPLK)","port":8084,"path":"/","available":true},
               {"id":"websrv","name":"websrv","port":8080,"path":"/","available":false},
               {"id":"self","port":8090,"available":true},
               {"id":"bad","port":0,"available":true},
               {"id":"pldmgr","port":8084,"available":true}]}""",
        )!!
        assertEquals(listOf("orbit", "pldmgr"), info.webServices.map { it.id })
        assertEquals("PS5 Payload Manager (itsPLK)", info.webServices[1].name)
        assertEquals(listOf("orbit"), Discover.parse("""{"app":"ps5-tools","services":[{"id":"orbit","port":34177,"available":true}]}""")!!.webServices.map { it.id })
    }

    @Test
    fun orbitNotRunning() {
        val info = Discover.parse("""{"app":"ps5-tools","services":[{"id":"orbit","port":34177,"available":false}]}""")!!
        assertFalse(info.orbitAvailable)
        assertEquals(DEFAULT_HTTP_PORT, info.port)
        assertNull(info.remoteIp)
    }

    @Test
    fun remoteOffOrBadIpIsIgnored() {
        assertNull(Discover.parse("""{"app":"ps5-tools","remote":{"enabled":false,"ip":"100.64.0.7"}}""")!!.remoteIp)
        assertNull(Discover.parse("""{"app":"ps5-tools","remote":{"enabled":true,"ip":"nope"}}""")!!.remoteIp)
    }

    @Test
    fun badPortFallsBack() {
        assertEquals(DEFAULT_HTTP_PORT, Discover.parse("""{"app":"ps5-tools","http_port":0}""")!!.port)
        assertEquals(DEFAULT_HTTP_PORT, Discover.parse("""{"app":"ps5-tools","http_port":null}""")!!.port)
    }

    @Test
    fun rejectsOtherAppsAndGarbage() {
        assertNull(Discover.parse("""{"app":"something-else","name":"x"}"""))
        assertNull(Discover.parse("<html>"))
        assertNull(Discover.parse(""))
        assertNull(Discover.parse("""{"app":"ps5-tools","services":"oops"}"""))
    }
}
