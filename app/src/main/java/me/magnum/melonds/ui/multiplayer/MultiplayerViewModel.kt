package me.magnum.melonds.ui.multiplayer

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import dagger.hilt.android.lifecycle.HiltViewModel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import me.magnum.melonds.R
import me.magnum.melonds.domain.model.emulator.MultiplayerEvent
import me.magnum.melonds.domain.repositories.SettingsRepository
import me.magnum.melonds.domain.services.EmulatorManager
import javax.inject.Inject

@HiltViewModel
class MultiplayerViewModel @Inject constructor(
    private val manager: EmulatorManager,
    private val settings: SettingsRepository,
) : ViewModel() {
    val state = manager.lanState
    val lobbies = manager.lanLobbies.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    val players = manager.lanPlayers.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    val playerName = MutableStateFlow(settings.getLanPlayerName())
    val maxPlayers = MutableStateFlow(settings.getLanHostPlayerCount())
    val hostAddress = MutableStateFlow("")
    private val _busy = MutableStateFlow(false)
    val busy = _busy.asStateFlow()
    private val _error = MutableStateFlow<Int?>(null)
    val error = _error.asStateFlow()

    init {
        viewModelScope.launch {
            manager.multiplayerEvents.collect { event ->
                if (event is MultiplayerEvent.OperationFailed) {
                    _error.value = when (event.operation) {
                        MultiplayerEvent.Operation.Host -> R.string.multiplayer_host_failed
                        MultiplayerEvent.Operation.Join -> R.string.multiplayer_join_failed
                        MultiplayerEvent.Operation.Discovery -> R.string.multiplayer_discovery_failed
                    }
                }
            }
        }
    }

    fun refreshSettings() {
        playerName.value = settings.getLanPlayerName()
        maxPlayers.value = settings.getLanHostPlayerCount()
        _error.value = null
    }

    private fun validName(): Boolean {
        val name = playerName.value.trim()
        if (!isValidLanPlayerName(name)) {
            _error.value = R.string.multiplayer_name_invalid
            return false
        }
        return true
    }

    private fun runOperation(block: suspend () -> Unit) {
        if (_busy.value) return
        _busy.value = true
        _error.value = null
        viewModelScope.launch {
            try {
                block()
            } finally {
                _busy.value = false
            }
        }
    }

    fun host() {
        if (!validName()) return
        runOperation {
            if (!manager.startLanHost(playerName.value.trim(), maxPlayers.value)) {
                _error.value = R.string.multiplayer_host_failed
            }
        }
    }

    fun discover() = runOperation {
        if (!manager.startLanDiscovery()) _error.value = R.string.multiplayer_discovery_failed
    }

    fun join(address: String) {
        if (!validName()) return
        val host = address.trim()
        if (!isValidLanHost(host)) {
            _error.value = R.string.multiplayer_host_invalid
            return
        }

        runOperation {
            if (!manager.startLanClient(playerName.value.trim(), host)) _error.value = R.string.multiplayer_join_failed
        }
    }

    fun leave() = runOperation { manager.endLanSession() }

    fun close(onClosed: () -> Unit) {
        if (busy.value) return
        runOperation {
            manager.stopLanDiscovery()
            onClosed()
        }
    }
}

internal fun isValidLanPlayerName(name: String): Boolean =
    name.isNotBlank() && '\u0000' !in name && name.toByteArray(Charsets.UTF_8).size <= 31

internal fun isValidLanHost(host: String): Boolean =
    host.isNotBlank() && ':' !in host && '\u0000' !in host && host.toByteArray(Charsets.UTF_8).size <= 253
