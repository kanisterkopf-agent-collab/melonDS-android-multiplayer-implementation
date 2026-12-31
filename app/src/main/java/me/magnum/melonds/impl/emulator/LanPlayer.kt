package me.magnum.melonds.impl.emulator

/** Status uses LAN::PlayerStatus (none, client, host, connecting, disconnected: 0..4). */
data class LanPlayer(
    val id: Int,
    val name: String,
    val status: Int,
    val address: String,
    val ping: Long,
    val isLocalPlayer: Boolean,
)
