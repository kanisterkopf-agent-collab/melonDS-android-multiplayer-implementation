package me.magnum.melonds.domain.model.emulator

sealed class EmulatorEvent {
    data class RumbleStart(val duration: Int) : EmulatorEvent()
    data object RumbleStop : EmulatorEvent()
    data class Stop(val reason: Reason) : EmulatorEvent() {
        enum class Reason {
            GBAModeNotSupported,
            BadExceptionRegion,
            PowerOff,
        }

        sealed class MultiplayerEvent {
            data class StateChanged(val state: State) : MultiplayerEvent()
            data class OperationFailed(val operation: Operation) : MultiplayerEvent()

            enum class State { Idle, Discovering, Hosting, Joined }
            enum class Operation { Host, Join, Discovery }
        }
    }
}