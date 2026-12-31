package me.magnum.melonds.ui.multiplayer

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class MultiplayerValidationTest {
    @Test
    fun playerNameUsesUtf8ByteLimit() {
        assertTrue(isValidLanPlayerName("a".repeat(31)))
        assertTrue(isValidLanPlayerName("é".repeat(15)))
        assertFalse(isValidLanPlayerName("é".repeat(16)))
        assertFalse(isValidLanPlayerName("  "))
        assertFalse(isValidLanPlayerName("player\u0000"))
    }

    @Test
    fun hostDoesNotAcceptPortOrEmptyValue() {
        assertTrue(isValidLanHost("192.168.1.5"))
        assertTrue(isValidLanHost("desktop.local"))
        assertFalse(isValidLanHost("  "))
        assertFalse(isValidLanHost("desktop.local:7064"))
        assertFalse(isValidLanHost("x".repeat(254)))
    }
}
