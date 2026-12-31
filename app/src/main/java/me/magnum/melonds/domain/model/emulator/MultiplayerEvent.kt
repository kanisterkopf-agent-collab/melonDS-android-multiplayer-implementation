package me.magnum.melonds.domain.model.emulator

sealed class MultiplayerEvent {
    data class StateChanged(val state: State) : MultiplayerEvent()
    data class OperationFailed(val operation: Operation) : MultiplayerEvent()

    enum class State { Idle, Discovering, Hosting, Joined }
    enum class Operation { Host, Join, Discovery }
}
