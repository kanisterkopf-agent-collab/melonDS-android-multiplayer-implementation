package me.magnum.melonds.impl.emulator

/** Status is the LAN discovery value: 0 = idle, 1 = playing. */
data class LanLobby(
    val host: String,
    val sessionName: String,
    val players: Int,
    val maxPlayers: Int,
    val status: Int,
)
