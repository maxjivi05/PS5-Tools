package dev.ps5tools.remote.ui

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DeviceLoginTest {
    @Test
    fun acceptsKnownSignInPages() {
        assertTrue(DeviceLogin.allowed("https://github.com/login/device", "1B72-3FDD"))
        assertTrue(DeviceLogin.allowed("https://www.google.com/device", "ABCDEFGH"))
    }

    @Test
    fun rejectsOtherPagesAndCodes() {
        assertFalse(DeviceLogin.allowed("http://github.com/login/device", "1B72-3FDD"))
        assertFalse(DeviceLogin.allowed("https://github.com.evil.example/login/device", "1B72-3FDD"))
        assertFalse(DeviceLogin.allowed("https://evil@github.com/login/device", "1B72-3FDD"))
        assertFalse(DeviceLogin.allowed("https://github.com:8443/login/device", "1B72-3FDD"))
        assertFalse(DeviceLogin.allowed("https://github.com/login/device", "x'; alert(1)"))
        assertFalse(DeviceLogin.allowed("not a url", "1B72-3FDD"))
    }
}
